idf_component_register(
    SRCS
        "canvas.cpp"
        "tft_gfx.cpp"
        "scanner_gui.cpp"
        "scanner_ui.cpp"

    INCLUDE_DIRS
        "include"

    # Japanese bitmap fonts, the same files as the Setter's (make_jp_font.py); ui18 = order-screen font (tools/make_ui_font.py)
    EMBED_FILES
        "fonts/jp16.bin"
        "fonts/jp24.bin"
        "fonts/ui18.bin"

    REQUIRES
        scanner_display
        server_client
        freertos
        log
        heap
)
