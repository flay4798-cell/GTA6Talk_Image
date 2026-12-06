// Тест ядра на Linux: читает настоящий лист из minimap.ytd (sheet.raw) и иконку (icon.rgba + размеры), патчит ячейку, пишет результат.
#include "../src/bc3_patch.h"
#include <cstdio>
#include <cstdlib>
int main(int argc, char** argv)
{
    if (argc < 8) { std::printf("usage: sheet.raw icon.rgba w h col row out.raw\n"); return 1; }
    std::vector<uint8_t> sheet(1024 * 1024), icon;
    FILE* f = fopen(argv[1], "rb"); if (!f || fread(sheet.data(), 1, sheet.size(), f) != sheet.size()) { std::puts("bad sheet"); return 2; } fclose(f);
    int w = atoi(argv[3]), h = atoi(argv[4]), col = atoi(argv[5]), row = atoi(argv[6]);
    icon.resize((size_t)w * h * 4); f = fopen(argv[2], "rb"); if (!f || fread(icon.data(), 1, icon.size(), f) != icon.size()) { std::puts("bad icon"); return 3; } fclose(f);
    std::printf("sheet hash = 0x%016llxULL\n", (unsigned long long)rbl::Fnv1a64(sheet.data(), sheet.size()));
    uint8_t cell[64 * 64 * 4]; rbl::ResizeToCell(icon.data(), w, h, cell);
    rbl::PatchCell(sheet.data(), col, row, cell);
    std::printf("patched hash = 0x%016llxULL\n", (unsigned long long)rbl::Fnv1a64(sheet.data(), sheet.size()));
    f = fopen(argv[7], "wb"); fwrite(sheet.data(), 1, sheet.size(), f); fclose(f);
    return 0;
}
