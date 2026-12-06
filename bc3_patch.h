// bc3_patch.h — переносимое ядро (без Windows API): уменьшение иконки до 64x64, кодирование в BC3 (DXT5)
// и вставка в ячейку листа blips_texturesheet_NG (1024x1024, BC3). Проверяется тестом test/test_patch.cpp на Linux.
#pragma once
#include <cstdint>
#include <cstring>
#include <cstddef>
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace rbl {

static const int kSheetSize = 1024;               // лист 1024x1024
static const int kCellSize  = 64;                 // ячейка 64x64 пикселя = 16x16 блоков BC3
static const int kSheetPitch = (kSheetSize / 4) * 16;   // байт в одной строке блоков = 4096

inline uint64_t Fnv1a64(const void* data, size_t n)
{
    const uint8_t* p = (const uint8_t*)data; uint64_t h = 1469598103934665603ULL;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
    return h;
}

// Уменьшение произвольной RGBA-картинки до 64x64 с сохранением пропорций (пустые поля прозрачные),
// усреднение с premultiplied alpha, чтобы не было тёмной каймы.
inline void ResizeToCell(const uint8_t* src, int sw, int sh, uint8_t* dst /*D*D*4*/, int D = kCellSize)
{
    const float margin = 0.0f;
    std::memset(dst, 0, (size_t)D * D * 4);
    // ограничивающий прямоугольник непрозрачных пикселей — чтобы иконка занимала всю ячейку
    int x0 = sw, y0 = sh, x1 = -1, y1 = -1;
    for (int y = 0; y < sh; y++) for (int x = 0; x < sw; x++) if (src[(y * sw + x) * 4 + 3] > 8) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y); }
    if (x1 < 0) return;
    int cw = x1 - x0 + 1, ch = y1 - y0 + 1;
    float scale = (float)(D - 2) / (float)std::max(cw, ch);        // 1 px запаса со всех сторон
    float ow = cw * scale, oh = ch * scale;
    float ox = (D - ow) * 0.5f + margin, oy = (D - oh) * 0.5f + margin;
    for (int dy = 0; dy < D; dy++) for (int dx = 0; dx < D; dx++)
    {
        // область исходной картинки, попадающая в пиксель назначения
        float sx0 = x0 + (dx - ox) / scale, sx1 = x0 + (dx + 1 - ox) / scale;
        float sy0 = y0 + (dy - oy) / scale, sy1 = y0 + (dy + 1 - oy) / scale;
        int ix0 = (int)std::floor(sx0), ix1 = (int)std::ceil(sx1), iy0 = (int)std::floor(sy0), iy1 = (int)std::ceil(sy1);
        double r = 0, g = 0, b = 0, a = 0, wsum = 0;
        for (int y = iy0; y < iy1; y++) for (int x = ix0; x < ix1; x++)
        {
            float wx = std::min<float>(x + 1, sx1) - std::max<float>(x, sx0), wy = std::min<float>(y + 1, sy1) - std::max<float>(y, sy0);
            if (wx <= 0 || wy <= 0) continue;
            float w = wx * wy; wsum += w;
            if (x < 0 || y < 0 || x >= sw || y >= sh) continue;      // за пределами — прозрачно
            const uint8_t* p = src + (y * sw + x) * 4; float al = p[3] / 255.0f;
            r += w * al * p[0]; g += w * al * p[1]; b += w * al * p[2]; a += w * al;
        }
        if (wsum <= 0) continue;
        uint8_t* o = dst + (dy * D + dx) * 4; double al = a / wsum;
        if (al > 0.0001) { o[0] = (uint8_t)std::min(255.0, r / a + 0.5); o[1] = (uint8_t)std::min(255.0, g / a + 0.5); o[2] = (uint8_t)std::min(255.0, b / a + 0.5); }
        o[3] = (uint8_t)std::min(255.0, al * 255.0 + 0.5);
    }
}

inline uint16_t To565(int r, int g, int b) { return (uint16_t)(((r * 31 + 127) / 255) << 11 | ((g * 63 + 127) / 255) << 5 | ((b * 31 + 127) / 255)); }
inline void From565(uint16_t c, int& r, int& g, int& b) { int R = c >> 11, G = (c >> 5) & 63, B = c & 31; r = (R << 3) | (R >> 2); g = (G << 2) | (G >> 4); b = (B << 3) | (B >> 2); }

// Один блок BC3: 16 байт = 8 байт альфа + 8 байт цвет. px — 16 пикселей RGBA (строка за строкой).
inline void EncodeBC3Block(const uint8_t* px, uint8_t* out)
{
    // --- альфа ---
    int amin = 255, amax = 0;
    for (int i = 0; i < 16; i++) { amin = std::min<int>(amin, px[i * 4 + 3]); amax = std::max<int>(amax, px[i * 4 + 3]); }
    int a0 = amax, a1 = amin;                      // a0 > a1 → режим с 8 значениями
    int apal[8]; apal[0] = a0; apal[1] = a1;
    for (int k = 1; k <= 6; k++) apal[1 + k] = ((7 - k) * a0 + k * a1) / 7;
    uint64_t abits = 0;
    for (int i = 0; i < 16; i++)
    {
        int best = 0, bd = 1 << 30;
        for (int k = 0; k < 8; k++) { int d = std::abs(apal[k] - (int)px[i * 4 + 3]); if (d < bd) { bd = d; best = k; } }
        if (a0 == a1) best = 0;
        abits |= (uint64_t)best << (3 * i);
    }
    out[0] = (uint8_t)a0; out[1] = (uint8_t)a1;
    for (int i = 0; i < 6; i++) out[2 + i] = (uint8_t)(abits >> (8 * i));
    // --- цвет: крайние по яркости пиксели среди видимых ---
    int lmin = 1 << 30, lmax = -1, imin = -1, imax = -1;
    for (int i = 0; i < 16; i++)
    {
        if (px[i * 4 + 3] < 8) continue;
        int l = px[i * 4] * 299 + px[i * 4 + 1] * 587 + px[i * 4 + 2] * 114;
        if (l < lmin) { lmin = l; imin = i; } if (l > lmax) { lmax = l; imax = i; }
    }
    uint16_t c0, c1;
    if (imin < 0) { c0 = 1; c1 = 0; }              // блок полностью прозрачный: цвет не важен
    else { c0 = To565(px[imax * 4], px[imax * 4 + 1], px[imax * 4 + 2]); c1 = To565(px[imin * 4], px[imin * 4 + 1], px[imin * 4 + 2]); }
    if (c0 < c1) std::swap(c0, c1);
    if (c0 == c1) { if (c0 < 0xFFFF) c0++; else c1--; }   // 4-цветовой режим требует c0 > c1
    int cr[4], cg[4], cb[4];
    From565(c0, cr[0], cg[0], cb[0]); From565(c1, cr[1], cg[1], cb[1]);
    for (int ch = 0; ch < 3; ch++) { int* c = ch == 0 ? cr : (ch == 1 ? cg : cb); c[2] = (2 * c[0] + c[1]) / 3; c[3] = (c[0] + 2 * c[1]) / 3; }
    uint32_t cbits = 0;
    for (int i = 0; i < 16; i++)
    {
        int best = 0, bd = 1 << 30;
        for (int k = 0; k < 4; k++)
        {
            int dr = cr[k] - px[i * 4], dg = cg[k] - px[i * 4 + 1], db = cb[k] - px[i * 4 + 2]; int d = dr * dr + dg * dg + db * db;
            if (d < bd) { bd = d; best = k; }
        }
        cbits |= (uint32_t)best << (2 * i);
    }
    out[8] = (uint8_t)c0; out[9] = (uint8_t)(c0 >> 8); out[10] = (uint8_t)c1; out[11] = (uint8_t)(c1 >> 8);
    for (int i = 0; i < 4; i++) out[12 + i] = (uint8_t)(cbits >> (8 * i));
}

// Записать иконку cell x cell RGBA в ячейку (col,row) листа BC3 размером sheetSize (mip 0: 1024/64, mip 1: 512/32, mip 2: 256/16 ...).
inline void PatchCellEx(uint8_t* sheet, int sheetSize, int cell, int col, int row, const uint8_t* rgba)
{
    const size_t pitch = (size_t)(sheetSize / 4) * 16;
    for (int by = 0; by < cell / 4; by++) for (int bx = 0; bx < cell / 4; bx++)
    {
        uint8_t blk[64];
        for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) std::memcpy(blk + (y * 4 + x) * 4, rgba + ((by * 4 + y) * cell + bx * 4 + x) * 4, 4);
        uint8_t* dst = sheet + (size_t)(row * (cell / 4) + by) * pitch + (size_t)(col * (cell / 4) + bx) * 16;
        EncodeBC3Block(blk, dst);
    }
}

// Записать иконку 64x64 RGBA в ячейку (col,row) листа BC3 1024x1024 (mip 0).
inline void PatchCell(uint8_t* sheet, int col, int row, const uint8_t* rgba64)
{
    PatchCellEx(sheet, kSheetSize, kCellSize, col, row, rgba64);
}

// ---------- опознание листа блипов по содержимому (не зависит от версии игры) ----------
// Байты одной ячейки (col,row): 16 строк блоков по 256 байт. Возвращает хэш ячейки.
inline uint64_t CellHash(const uint8_t* sheet, int col, int row)
{
    uint64_t h = 1469598103934665603ULL;
    for (int by = 0; by < kCellSize / 4; by++)
    {
        const uint8_t* p = sheet + (size_t)(row * (kCellSize / 4) + by) * kSheetPitch + (size_t)col * (kCellSize / 4) * 16;
        for (int i = 0; i < (kCellSize / 4) * 16; i++) { h ^= p[i]; h *= 1099511628211ULL; }
    }
    return h;
}

// Сколько блоков ячейки не полностью прозрачные (a0 или a1 альфы ненулевые). Пустая ячейка даёт 0.
inline int CellOpaqueBlocks(const uint8_t* sheet, int col, int row)
{
    int n = 0;
    for (int by = 0; by < kCellSize / 4; by++) for (int bx = 0; bx < kCellSize / 4; bx++)
    {
        const uint8_t* b = sheet + (size_t)(row * (kCellSize / 4) + by) * kSheetPitch + (size_t)(col * (kCellSize / 4) + bx) * 16;
        if (b[0] | b[1]) n++;
    }
    return n;
}

// Признак листа блипов: справа от целевой ячейки лежат три одинаковых непустых значка (одинаковые «замки»
// в ячейках col+1..col+3 той же строки). У обычных текстур 1024x1024 такого совпадения почти не бывает.
inline bool LooksLikeBlipSheet(const uint8_t* sheet, int col, int row)
{
    if (col < 0 || row < 0 || col + 3 >= kSheetSize / kCellSize || row >= kSheetSize / kCellSize) return false;
    if (CellOpaqueBlocks(sheet, col + 1, row) < 48) return false;
    uint64_t a = CellHash(sheet, col + 1, row);
    return a == CellHash(sheet, col + 2, row) && a == CellHash(sheet, col + 3, row);
}

} // namespace rbl
