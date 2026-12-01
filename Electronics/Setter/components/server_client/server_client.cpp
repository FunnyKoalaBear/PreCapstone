#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>

#include <esp_log.h>
#include "esp_http_client.h"
#include "cJSON.h"

#include "server_client.hpp"
#include "wifi.hpp"


namespace {
    static const char *TAG = "server_client";

    const char *language_cookie = "django_language=en";

    // a 10-item page is about 3 KB (Japanese text arrives as \uXXXX); on the heap so it never overflows a task stack
    constexpr size_t LIST_REPLY_SIZE = 8192;

    // Drawing bitmap reply: 12-byte header ("DW", format 1, encoding, u16 w, u16 h, u32 version), then the pixels
    constexpr int BITMAP_HEADER = 12;
    constexpr int BITMAP_MAX_REPLY = BITMAP_HEADER + drawing_bitmap_t::MAX_STRIDE * drawing_bitmap_t::MAX_H;
    enum { ENC_RAW = 0, ENC_RLE = 1 };

    uint16_t le16(const uint8_t *p) { return p[0] | (p[1] << 8); }
    uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

    // RLE: per row, run lengths alternating white, black, white.. (first may be 0); a 255 byte adds 255 and continues
    bool decode_rle(const uint8_t *p, const uint8_t *end, drawing_bitmap_t &d)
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

    // Checks the header and unpacks the pixels into d
    bool decode_bitmap(const uint8_t *data, int len, drawing_bitmap_t &d)
    {
        if (len < BITMAP_HEADER || data[0] != 'D' || data[1] != 'W' || data[2] != 1) {
            return false;
        }
        d.w = le16(data + 4);
        d.h = le16(data + 6);
        d.version = le32(data + 8);
        if (d.w < 1 || d.h < 1 || d.w > drawing_bitmap_t::MAX_W || d.h > drawing_bitmap_t::MAX_H) {
            return false;
        }
        const uint8_t *p = data + BITMAP_HEADER, *end = data + len;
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

    int json_int(const cJSON *obj, const char *key)
    {
        const cJSON *v = cJSON_GetObjectItem(obj, key);
        return cJSON_IsNumber(v) ? v->valueint : 0;
    }

    void json_str(const cJSON *obj, const char *key, char *out, size_t out_size)
    {
        const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(obj, key));
        strlcpy(out, s ? s : "", out_size);
    }
}


void SERVER_CLIENT::set_language(bool japanese)
{
    language_cookie = japanese ? "django_language=ja" : "django_language=en";
}


//makes a JSON ouput for a scan read
bool SERVER_CLIENT::send_scan(const char *uid)
{
    char body[64];
    snprintf(body, sizeof(body), "{\"tag_uid\":\"%s\"}", uid);

    char reply[256];
    int status = request(true, CONFIG_FACTORY_SERVER_SCAN_PATH, body, reply, sizeof(reply));
    return status >= 200 && status < 300;
}


// GET /api/assignable-items/?offset=..&limit=..&sort=.. and copy the rows into `items`
bool SERVER_CLIENT::fetch_items(int offset, int limit, const char *sort, setter_item_t *items, int max_items, int *count, int *total)
{
    *count = 0;
    *total = 0;

    char path[128];
    snprintf(path, sizeof(path), "%s?offset=%d&limit=%d&sort=%s", CONFIG_FACTORY_SERVER_ITEMS_PATH, offset, limit, sort);

    char *reply = static_cast<char *>(malloc(LIST_REPLY_SIZE));
    if (!reply) {
        ESP_LOGE(TAG, "no memory for the item list");
        return false;
    }

    bool ok = false;
    int status = request(false, path, nullptr, reply, LIST_REPLY_SIZE);

    if (status == 200) {
        cJSON *root = cJSON_Parse(reply);
        const cJSON *list = cJSON_GetObjectItem(root, "items");

        if (cJSON_IsArray(list)) {
            *total = json_int(root, "total");

            const cJSON *row;
            cJSON_ArrayForEach(row, list) {
                if (*count >= max_items) {
                    break;
                }
                setter_item_t &item = items[*count];
                item.id = json_int(row, "id");
                json_str(row, "item", item.code, sizeof(item.code));
                json_str(row, "part", item.part, sizeof(item.part));
                json_str(row, "customer", item.customer, sizeof(item.customer));
                json_str(row, "order_number", item.order_number, sizeof(item.order_number));
                json_str(row, "due", item.due, sizeof(item.due));
                json_str(row, "ordered", item.ordered, sizeof(item.ordered));
                item.linked = json_int(row, "linked");
                item.boxes = json_int(row, "boxes");
                item.quantity = json_int(row, "quantity");
                item.steps = json_int(row, "steps");
                json_str(row, "status", item.status, sizeof(item.status));
                (*count)++;
            }
            ok = true;
        } else {
            ESP_LOGW(TAG, "item list reply is not the expected JSON");
        }

        cJSON_Delete(root);   // cJSON allocates every node: always free the tree
    }

    free(reply);
    return ok;
}


// POST /api/assign/ and turn the HTTP status into an assign_state_t
assign_result_t SERVER_CLIENT::assign(const char *uid, int item_id, bool replace)
{
    assign_result_t result = {};

    char body[112];
    snprintf(body, sizeof(body), "{\"tag_uid\":\"%s\",\"item\":%d%s}", uid, item_id, replace ? ",\"replace\":true" : "");

    char reply[512];
    int status = request(true, CONFIG_FACTORY_SERVER_ASSIGN_PATH, body, reply, sizeof(reply));
    cJSON *root = cJSON_Parse(reply);

    switch (status) {
        case 200:
            result.state = assign_state_t::ASSIGNED;
            result.linked = json_int(root, "linked");
            result.boxes = json_int(root, "boxes");
            strlcpy(result.message, "Assigned, printing", sizeof(result.message));
            json_str(root, "released", result.released, sizeof(result.released));
            break;
        case 409: {
            result.state = assign_state_t::REFUSED;
            json_str(root, "detail", result.message, sizeof(result.message));
            char reason[24];
            json_str(root, "reason", reason, sizeof(reason));
            result.tag_in_use = strcmp(reason, "tag_in_use") == 0;
            json_str(root, "current_item", result.current_item, sizeof(result.current_item));
            break;
        }
        case 401:
            result.state = assign_state_t::BAD_KEY;
            strlcpy(result.message, "Device key error", sizeof(result.message));
            break;
        case 400:
            result.state = assign_state_t::INVALID;
            strlcpy(result.message, "Request error", sizeof(result.message));
            break;
        default:
            result.state = assign_state_t::SERVER_ERROR;
            strlcpy(result.message, "Server error", sizeof(result.message));
            break;
    }

    cJSON_Delete(root);
    return result;
}


int SERVER_CLIENT::request(bool post, const char *path, const char *body, char *reply, size_t reply_size)
{
    reply[0] = '\0';

    int status = -1;
    esp_http_client_handle_t client = open(post, path, body, &status);

    if (status > 0) {
        int n = esp_http_client_read_response(client, reply, reply_size - 1);
        reply[n > 0 ? n : 0] = '\0';
        if (n >= (int)reply_size - 1) {
            ESP_LOGW(TAG, "reply cut at %u bytes", (unsigned)reply_size - 1);
        }
    }

    finish(client);
    return status;
}


// GET /api/items/<id>/drawing-pixels/?w=..&h=.. and hand the pixels to the sink as they arrive
drawing_state_t SERVER_CLIENT::fetch_drawing(int item_id, const picture_sink_t &sink)
{
    char path[96];
    snprintf(path, sizeof(path), CONFIG_FACTORY_SERVER_DRAWING_PATH "?w=%d&h=%d", item_id, sink.width, sink.height);

    int status = -1;
    esp_http_client_handle_t client = open(false, path, nullptr, &status);

    drawing_state_t state = drawing_state_t::FAILED;
    switch (status) {
        case 200: state = read_picture(client, sink); break;
        case 404: state = drawing_state_t::NO_DRAWING; break;
        case 422: state = drawing_state_t::UNREADABLE; break;
        case 401: state = drawing_state_t::BAD_KEY; break;
        default: break;
    }

    finish(client);
    return state;
}


// GET /api/items/<id>/drawing-bitmap/?w=..&h=..[&have=version]: about 1-3 KB instead of the 276 KB drawing screen
drawing_state_t SERVER_CLIENT::fetch_drawing_bitmap(int item_id, drawing_bitmap_t &d)
{
    const bool have = d.valid && d.item_id == item_id;
    char path[128];
    int n = snprintf(path, sizeof(path), CONFIG_FACTORY_SERVER_BITMAP_PATH "?w=%d&h=%d",
                     item_id, drawing_bitmap_t::MAX_W, drawing_bitmap_t::MAX_H);
    if (have && n > 0 && n < (int)sizeof(path)) {
        snprintf(path + n, sizeof(path) - n, "&have=%08lx", (unsigned long)d.version);
    }

    int status = -1;
    esp_http_client_handle_t client = open(false, path, nullptr, &status);
    drawing_state_t state = drawing_state_t::FAILED;

    if (status == 304 && have) {
        state = drawing_state_t::SHOWN;   // d already holds it
    } else if (status == 200) {
        const int64_t length = esp_http_client_get_content_length(client);
        uint8_t *buf = (length > 0 && length <= BITMAP_MAX_REPLY) ? static_cast<uint8_t *>(malloc(length)) : nullptr;
        int got = 0;
        while (buf && got < length) {
            const int r = esp_http_client_read(client, reinterpret_cast<char *>(buf) + got, length - got);
            if (r <= 0) {
                break;
            }
            got += r;
        }
        if (buf && got == length && decode_bitmap(buf, got, d)) {
            d.valid = true;
            d.item_id = item_id;
            state = drawing_state_t::SHOWN;
        } else {
            ESP_LOGW(TAG, "drawing bitmap not usable (%lld bytes, got %d)", (long long)length, got);
        }
        free(buf);
    } else if (status == 404) {
        state = drawing_state_t::NO_DRAWING;
    } else if (status == 422) {
        state = drawing_state_t::UNREADABLE;
    } else if (status == 401) {
        state = drawing_state_t::BAD_KEY;
    }

    if (state != drawing_state_t::SHOWN) {
        d.valid = false;
    }
    finish(client);
    return state;
}


// Fills the sink's buffer with whole rows straight from the socket, then draws them: never more than one band in RAM
drawing_state_t SERVER_CLIENT::read_picture(esp_http_client_handle_t client, const picture_sink_t &sink)
{
    const int row_bytes = sink.width * 2;
    const int64_t expected = (int64_t)row_bytes * sink.height;
    const int64_t length = esp_http_client_get_content_length(client);
    if (length > 0 && length != expected) {
        ESP_LOGW(TAG, "drawing is %lld bytes, expected %lld", (long long)length, (long long)expected);
        return drawing_state_t::FAILED;
    }

    char *buffer = reinterpret_cast<char *>(sink.buffer);
    int y = 0;
    while (y < sink.height) {
        const int rows = std::min(sink.buffer_rows, sink.height - y);
        const int want = rows * row_bytes;
        int got = 0;
        while (got < want) {
            int n = esp_http_client_read(client, buffer + got, want - got);
            if (n <= 0) {
                ESP_LOGW(TAG, "drawing cut short at row %d", y);
                return drawing_state_t::FAILED;
            }
            got += n;
        }
        if (!sink.draw_rows(sink.ctx, y, rows, sink.buffer)) {
            return drawing_state_t::FAILED;
        }
        y += rows;
    }
    return drawing_state_t::SHOWN;
}


esp_http_client_handle_t SERVER_CLIENT::open(bool post, const char *path, const char *body, int *status)
{
    *status = -1;

    WIFI wifi;
    if (!wifi.connected()) {
        ESP_LOGW(TAG, "WiFi not connected, request not sent");
        return nullptr;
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
        return nullptr;
    }

    esp_http_client_set_header(client, "X-API-Key", CONFIG_FACTORY_API_KEY);
    esp_http_client_set_header(client, "Cookie", language_cookie);   // language of the "detail" text
    esp_http_client_set_header(client, "Accept-Encoding", "identity");   // never gzip: the pixels go straight to the panel
    if (post) {
        esp_http_client_set_header(client, "Content-Type", "application/json");
    }

    // open -> write body -> read headers; the caller reads the body (perform() can't hand it back to us)
    int body_len = post ? strlen(body) : 0;
    esp_err_t err = esp_http_client_open(client, body_len);

    if (err == ESP_OK && body_len > 0 && esp_http_client_write(client, body, body_len) != body_len) {
        err = ESP_FAIL;
    }

    if (err == ESP_OK && esp_http_client_fetch_headers(client) >= 0) {
        *status = esp_http_client_get_status_code(client);
    } else {
        ESP_LOGW(TAG, "request failed: %s", err == ESP_OK ? "no reply" : esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "%s %s -> %d", post ? "POST" : "GET", url, *status);
    return client;
}


//cleaning memory
void SERVER_CLIENT::finish(esp_http_client_handle_t client)
{
    if (client) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
    }
}
