idf_component_register(
    SRCS
        "canvas.cpp"
        "setter_gui.cpp"

    INCLUDE_DIRS
        "include"

    # Japanese bitmap fonts made by tools/make_jp_font.py; ui18 = the Scanner's 18 px font (Scanner/tools/make_ui_font.py)
    EMBED_FILES
        "fonts/jp16.bin"
        "fonts/jp24.bin"
        "fonts/ui18.bin"

    REQUIRES
        setter_app
        setter_display
        freertos
        log
        heap
)
