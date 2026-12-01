#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <esp_log.h>
#include "esp_http_client.h"
#include "cJSON.h"

#include "server_client.hpp"
#include "wifi.hpp"


namespace {
    static const char *TAG = "server_client";

    void json_str(const cJSON *obj, const char *key, char *out, size_t out_size)
    {
        const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(obj, key));
        strlcpy(out, s ? s : "", out_size);
    }

    int json_int(const cJSON *obj, const char *key)
    {
        const cJSON *v = cJSON_GetObjectItem(obj, key);
        return cJSON_IsNumber(v) ? v->valueint : 0;
    }

    // Drawing reply: 12-byte header ("DW", format 1, encoding, u16 w, u16 h, u32 version), then the pixels
    constexpr int DRAWING_HEADER = 12;
    constexpr int DRAWING_MAX_REPLY = DRAWING_HEADER + drawing_t::MAX_STRIDE * drawing_t::MAX_H;   // the server never sends more
    enum { ENC_RAW = 0, ENC_RLE = 1 };

    uint16_t le16(const uint8_t *p) { return p[0] | (p[1] << 8); }
    uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

    // RLE: per row, run lengths alternating white, black, white.. (first run may be 0); a 255 byte adds 255 and continues
    bool decode_rle(const uint8_t *p, const uint8_t *end, drawing_t &d)
    {
        const int stride = d.stride();
        memset(d.bits, 0, stride * d.h);
        for (int y = 0; y < d.h; y++) {
            uint8_t *row = d.bits + y * stride;
            bool black = false;
            for (int x = 0; x < d.w;) {
                int run = 0;
                uint8_t b;
                do {
                    if (p >= end) {
                        return false;
                    }
                    b = *p++;
                    run += b;
                } while (b == 255);
                if (x + run > d.w) {
                    return false;
                }
                if (black) {
                    for (int i = x; i < x + run; i++) {
                        row[i >> 3] |= 0x80 >> (i & 7);
                    }
                }
                x += run;
                black = !black;
            }
        }
        return true;
    }

    // Checks the header and unpacks the pixels into d (d.valid stays false on bad data)
    bool decode_drawing(const uint8_t *data, int len, drawing_t &d)
    {
        if (len < DRAWING_HEADER || data[0] != 'D' || data[1] != 'W' || data[2] != 1) {
            return false;
        }
        d.w = le16(data + 4);
        d.h = le16(data + 6);
        d.version = le32(data + 8);
        if (d.w < 1 || d.h < 1 || d.w > drawing_t::MAX_W || d.h > drawing_t::MAX_H) {
            return false;
        }
        const uint8_t *p = data + DRAWING_HEADER, *end = data + len;
        if (data[3] == ENC_RLE) {
            return decode_rle(p, end, d);
        }
        const int size = d.stride() * d.h;
        if (data[3] != ENC_RAW || end - p < size) {
            return false;
        }
        memcpy(d.bits, p, size);
        return true;
    }
}


// POST {"tag_uid": "..."} and turn the reply into a scan_state_t
scan_result_t SERVER_CLIENT::send_scan(const char *uid)
{
    scan_result_t result = {};
    strlcpy(result.uid, uid, sizeof(result.uid));

    char body[64];
    snprintf(body, sizeof(body), "{\"tag_uid\":\"%s\"}", uid);

    char reply[512];   // a scan reply is about 250 bytes
    const int status = request(true, CONFIG_FACTORY_SERVER_SCAN_PATH, body, reply, sizeof(reply));
    cJSON *root = cJSON_Parse(reply);   // nullptr if the body is empty or not JSON

    if (status >= 200 && status < 300) {
        const char *state = cJSON_GetStringValue(cJSON_GetObjectItem(root, "state"));
        if (state && strcmp(state, "finished") == 0) {
            result.state = scan_state_t::FINISHED;
        } else if (state && strcmp(state, "duplicate") == 0) {
            result.state = scan_state_t::DUPLICATE;
        } else {
            result.state = scan_state_t::RECORDED;
        }
        json_str(root, "item", result.item, sizeof(result.item));
        json_str(root, "process_name", result.process, sizeof(result.process));
        json_str(root, "event_type", result.event_type, sizeof(result.event_type));
        json_str(root, "status", result.status, sizeof(result.status));
    } else if (status == 404) {
        result.state = scan_state_t::UNASSIGNED;
    } else if (status == 401) {
        result.state = scan_state_t::BAD_KEY;
    } else if (status == 400 || status == 405) {
        result.state = scan_state_t::INVALID;
    } else {
        result.state = scan_state_t::SERVER_ERROR;
    }

    cJSON_Delete(root);   // cJSON allocates every node: always free the tree
    return result;
}


// GET /api/scan-preview/?tag_uid=.. and copy the order and next step out of the reply
scan_preview_t SERVER_CLIENT::preview(const char *uid)
{
    scan_preview_t p = {};
    strlcpy(p.uid, uid, sizeof(p.uid));

    char path[96];
    snprintf(path, sizeof(path), "%s?tag_uid=%s", CONFIG_FACTORY_SERVER_PREVIEW_PATH, uid);   // hex UID: no escaping needed

    char reply[1024];   // about 500 bytes, more with Japanese names
    const int status = request(false, path, nullptr, reply, sizeof(reply));
    cJSON *root = cJSON_Parse(reply);
    const char *state = cJSON_GetStringValue(cJSON_GetObjectItem(root, "state"));
    const char *error = cJSON_GetStringValue(cJSON_GetObjectItem(root, "error"));

    if (status == 200 && state) {
        p.state = strcmp(state, "finished") == 0 ? preview_state_t::FINISHED : preview_state_t::NEXT;
        json_str(root, "item", p.item, sizeof(p.item));
        json_str(root, "part", p.part, sizeof(p.part));
        json_str(root, "drawing_number", p.drawing, sizeof(p.drawing));
        json_str(root, "revision", p.revision, sizeof(p.revision));
        json_str(root, "material", p.material, sizeof(p.material));
        json_str(root, "customer", p.customer, sizeof(p.customer));
        json_str(root, "order_number", p.order_number, sizeof(p.order_number));
        json_str(root, "ordered", p.ordered, sizeof(p.ordered));
        json_str(root, "due", p.due, sizeof(p.due));
        json_str(root, "status", p.status, sizeof(p.status));
        json_str(root, "process_name", p.process, sizeof(p.process));
        json_str(root, "event_type", p.event_type, sizeof(p.event_type));
        p.quantity = json_int(root, "quantity");
        p.step = json_int(root, "step");
        p.steps = json_int(root, "steps");
    } else if (status == 404 && error && strcmp(error, "unassigned_tag") == 0) {
        p.state = preview_state_t::UNASSIGNED;
    } else if (status == 401) {
        p.state = preview_state_t::BAD_KEY;
    } else if (status == 400 || status == 404 || status == 405) {
        if (status == 404) {
            ESP_LOGW(TAG, "no %s on the server: update the factory server", CONFIG_FACTORY_SERVER_PREVIEW_PATH);
        }
        p.state = preview_state_t::INVALID;
    } else {
        p.state = preview_state_t::SERVER_ERROR;
    }

    cJSON_Delete(root);
    return p;
}


// GET /api/drawing-preview/?tag_uid=..&w=..&h=..[&have=version]: a 304 means d already holds this drawing
drawing_state_t SERVER_CLIENT::fetch_drawing(const char *uid, drawing_t &d)
{
#if !CONFIG_FACTORY_SERVER_DRAWINGS
    d.valid = false;   // switched off in menuconfig: always the placeholder
    return drawing_state_t::NONE;
#else
    const bool have = d.valid && strcmp(d.uid, uid) == 0;

    char path[160];
    int n = snprintf(path, sizeof(path), "%s?tag_uid=%s&w=%d&h=%d",
                     CONFIG_FACTORY_SERVER_DRAWING_PATH, uid, drawing_t::MAX_W, drawing_t::MAX_H);
    if (have && n > 0 && n < (int)sizeof(path)) {
        snprintf(path + n, sizeof(path) - n, "&have=%08lx", (unsigned long)d.version);
    }

    uint8_t *buf = static_cast<uint8_t *>(malloc(DRAWING_MAX_REPLY));   // heap, not the 10 KB task stack
    if (!buf) {
        ESP_LOGW(TAG, "no memory for the drawing download");
        d.valid = false;
        return drawing_state_t::FAILED;
    }

    int len = 0;
    const int status = get_binary(path, buf, DRAWING_MAX_REPLY, len);
    drawing_state_t result;

    if (status == 304 && have) {
        result = drawing_state_t::UNCHANGED;
    } else if (status == 200 && len > 0 && decode_drawing(buf, len, d)) {
        d.valid = true;
        strlcpy(d.uid, uid, sizeof(d.uid));
        ESP_LOGI(TAG, "drawing %dx%d, %d bytes (%s)", d.w, d.h, len, buf[3] == ENC_RLE ? "RLE" : "raw");
        result = drawing_state_t::NEW;
    } else {
        d.valid = false;
        result = status == 404 ? drawing_state_t::NONE : drawing_state_t::FAILED;
        if (result == drawing_state_t::FAILED) {
            ESP_LOGW(TAG, "drawing not usable (HTTP %d, %d bytes)", status, len);
        }
    }

    free(buf);
    return result;
#endif
}


int SERVER_CLIENT::get_binary(const char *path, uint8_t *buf, size_t size, int &len)
{
    len = -1;

    WIFI wifi;
    if (!wifi.connected()) {
        ESP_LOGW(TAG, "WiFi not connected, request not sent");
        return -1;
    }

    char url[256];
    snprintf(url, sizeof(url), "%s%s", CONFIG_FACTORY_SERVER_URL, path);

    esp_http_client_config_t config = {};
    config.url = url;
    config.method = HTTP_METHOD_GET;
    config.timeout_ms = CONFIG_FACTORY_SERVER_TIMEOUT_MS;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        ESP_LOGE(TAG, "esp_http_client_init failed");
        return -1;
    }
    esp_http_client_set_header(client, "X-API-Key", CONFIG_FACTORY_API_KEY);

    int status = -1;
    esp_err_t err = esp_http_client_open(client, 0);
    const int64_t content_length = err == ESP_OK ? esp_http_client_fetch_headers(client) : -1;

    if (content_length >= 0) {
        status = esp_http_client_get_status_code(client);
        if (content_length > (int64_t)size) {
            ESP_LOGW(TAG, "reply of %lld bytes is bigger than %u", content_length, (unsigned)size);
        } else {
            const int n = esp_http_client_read_response(client, reinterpret_cast<char *>(buf), size);
            len = n >= 0 ? n : -1;
        }
    } else {
        ESP_LOGW(TAG, "request failed: %s", err == ESP_OK ? "no reply" : esp_err_to_name(err));
    }

    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    ESP_LOGI(TAG, "GET %s -> %d", url, status);
    return status;
}


int SERVER_CLIENT::request(bool post, const char *path, const char *body, char *reply, size_t reply_size)
{
    reply[0] = '\0';

    WIFI wifi;
    if (!wifi.connected()) {
        ESP_LOGW(TAG, "WiFi not connected, request not sent");
        return -1;
    }

    //Building server url: base + path
    char url[192];
    snprintf(url, sizeof(url), "%s%s", CONFIG_FACTORY_SERVER_URL, path);

    //Filling in server details
    esp_http_client_config_t config = {};
    config.url = url;
    config.method = post ? HTTP_METHOD_POST : HTTP_METHOD_GET;
    config.timeout_ms = CONFIG_FACTORY_SERVER_TIMEOUT_MS;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        ESP_LOGE(TAG, "esp_http_client_init failed");
        return -1;
    }

    esp_http_client_set_header(client, "X-API-Key", CONFIG_FACTORY_API_KEY);
    esp_http_client_set_header(client, "Cookie", "django_language=en");   // English "status" text
    if (post) {
        esp_http_client_set_header(client, "Content-Type", "application/json");
    }

    // open -> write body -> read headers -> read body (perform() can't hand the body back to us)
    const int body_len = post ? strlen(body) : 0;
    int status = -1;
    esp_err_t err = esp_http_client_open(client, body_len);

    if (err == ESP_OK && body_len > 0 && esp_http_client_write(client, body, body_len) != body_len) {
        err = ESP_FAIL;
    }

    if (err == ESP_OK && esp_http_client_fetch_headers(client) >= 0) {
        status = esp_http_client_get_status_code(client);
        int n = esp_http_client_read_response(client, reply, reply_size - 1);
        reply[n > 0 ? n : 0] = '\0';
        if (n >= (int)reply_size - 1) {
            ESP_LOGW(TAG, "reply cut at %u bytes", (unsigned)reply_size - 1);
        }
    } else {
        ESP_LOGW(TAG, "request failed: %s", err == ESP_OK ? "no reply" : esp_err_to_name(err));
    }

    //cleaning memory
    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    ESP_LOGI(TAG, "%s %s -> %d", post ? "POST" : "GET", url, status);
    return status;
}
