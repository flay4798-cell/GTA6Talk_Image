#!/bin/sh
# Проверка ядра на Linux: нужен sheet.raw (1 МБ данных blips_texturesheet_NG из minimap.ytd) и icon.rgba (сырой RGBA вашей иконки).
g++ -O2 -o test_patch test_patch.cpp && ./test_patch sheet.raw icon.rgba 1536 1024 3 5 patched.raw
