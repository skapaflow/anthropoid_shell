/*
 * qrc - QR Code generator for the terminal.
 * Each QR module (pixel) is drawn with 2 x '█' (character 219 of code page 437),
 * so that it looks square in the terminal.
 *
 */
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define MAX_VER        40
#define MAX_SIZE       (MAX_VER * 4 + 17)
#define MAX_CODEWORDS  3706
#define MAX_BLOCKS     81
#define MAX_INPUT      3000

enum { ECC_L, ECC_M, ECC_Q, ECC_H };

static const int ECC_FORMAT_BITS[4] = { 1, 0, 3, 2 };

static const int ECC_PER_BLOCK[4][41] = {
    { -1,  7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28, 28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30 },
    { -1, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26, 26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28 },
    { -1, 13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26, 30, 28, 30, 30, 30, 30, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30 },
    { -1, 17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26, 28, 30, 24, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30 },
};

static const int NUM_BLOCKS[4][41] = {
    { -1, 1, 1, 1, 1, 1, 2, 2, 2, 2,  4,  4,  4,  4,  4,  6,  6,  6,  6,  7,  8,  8,  9,  9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25 },
    { -1, 1, 1, 1, 2, 2, 4, 4, 4, 5,  5,  5,  8,  9,  9, 10, 10, 11, 13, 14, 16, 17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49 },
    { -1, 1, 1, 2, 2, 4, 4, 6, 6, 8,  8,  8, 10, 12, 16, 12, 17, 16, 18, 21, 20, 23, 23, 25, 27, 29, 34, 34, 35, 38, 40, 43, 45, 48, 51, 53, 56, 59, 62, 65, 68 },
    { -1, 1, 1, 2, 4, 4, 4, 5, 6, 8,  8, 11, 11, 16, 16, 18, 16, 19, 21, 25, 25, 25, 34, 30, 32, 35, 37, 40, 42, 45, 48, 51, 54, 57, 60, 63, 66, 70, 74, 77, 81 },
};

static int     size;
static uint8_t mod[MAX_SIZE][MAX_SIZE];
static uint8_t isFn[MAX_SIZE][MAX_SIZE];

/* ---------- text output (UTF-8) ---------- */

static void writeUtf8(HANDLE h, const char *s)
{
    DWORD mode, n;
    if (GetConsoleMode(h, &mode)) {
        wchar_t w[2048];
        int len = MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 2048);
        if (len > 1) WriteConsoleW(h, w, len - 1, &n, NULL);
    } else {
        WriteFile(h, s, (DWORD)strlen(s), &n, NULL);
    }
}

static int fail(const char *msg)
{
    writeUtf8(GetStdHandle(STD_ERROR_HANDLE), "qrc: ");
    writeUtf8(GetStdHandle(STD_ERROR_HANDLE), msg);
    writeUtf8(GetStdHandle(STD_ERROR_HANDLE), "\r\n");
    return 1;
}

static void usage(HANDLE h)
{
    writeUtf8(h,
        "qrc - QR Code generator for the terminal\r\n"
        "\r\n"
        "Usage:\r\n"
        "  qrc [options] text...\r\n"
        "  command | qrc [options]\r\n"
        "\r\n"
        "Options:\r\n"
        "  -e L|M|Q|H   error correction level (default: M)\r\n"
        "  -b N         border width in modules (default: 4)\r\n"
        "  -i           invert the colors (use on a light background terminal)\r\n"
        "  --           end of options (useful if the text starts with '-')\r\n"
        "  -h           show this help\r\n"
        "\r\n"
        "Each QR pixel is drawn with 2 x '█' (character 219).\r\n"
        "By default light modules are '██' and dark ones are spaces,\r\n"
        "which scans correctly on a dark background terminal.\r\n"
        "The most compact mode (numeric, alphanumeric or byte) is picked automatically.\r\n");
}

/* ---------- Reed-Solomon over GF(256), polynomial 0x11D ---------- */

static int gfMul(int x, int y)
{
    int z = 0;
    for (int i = 7; i >= 0; i--) {
        z = (z << 1) ^ ((z >> 7) * 0x11D);
        z ^= ((y >> i) & 1) * x;
    }
    return z;
}

static void rsDivisor(int degree, uint8_t *res)
{
    int root = 1;
    memset(res, 0, degree);
    res[degree - 1] = 1;
    for (int i = 0; i < degree; i++) {
        for (int j = 0; j < degree; j++) {
            res[j] = (uint8_t)gfMul(res[j], root);
            if (j + 1 < degree) res[j] ^= res[j + 1];
        }
        root = gfMul(root, 0x02);
    }
}

static void rsRemainder(const uint8_t *data, int len, const uint8_t *div, int degree, uint8_t *res)
{
    memset(res, 0, degree);
    for (int i = 0; i < len; i++) {
        int factor = data[i] ^ res[0];
        memmove(res, res + 1, degree - 1);
        res[degree - 1] = 0;
        for (int j = 0; j < degree; j++)
            res[j] ^= (uint8_t)gfMul(div[j], factor);
    }
}

/* ---------- capacity ---------- */

static int rawDataModules(int ver)
{
    int r = (16 * ver + 128) * ver + 64;
    if (ver >= 2) {
        int n = ver / 7 + 2;
        r -= (25 * n - 10) * n - 55;
        if (ver >= 7) r -= 36;
    }
    return r;
}

static int dataCodewords(int ver, int ecl)
{
    return rawDataModules(ver) / 8 - ECC_PER_BLOCK[ecl][ver] * NUM_BLOCKS[ecl][ver];
}

/* ---------- data encoding (numeric, alphanumeric or byte) ---------- */

enum { MODE_NUMERIC, MODE_ALNUM, MODE_BYTE };

static const char ALNUM_CHARS[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";

static void appendBits(uint8_t *buf, int *nbits, unsigned val, int n)
{
    for (int i = n - 1; i >= 0; i--, (*nbits)++)
        buf[*nbits >> 3] |= (uint8_t)(((val >> i) & 1) << (7 - (*nbits & 7)));
}

static int alnumIndex(int c)
{
    const char *p = c ? strchr(ALNUM_CHARS, c) : NULL;
    return p ? (int)(p - ALNUM_CHARS) : -1;
}

/* picks the most compact mode that can represent the whole text */
static int pickMode(const uint8_t *text, int len)
{
    int mode = MODE_NUMERIC;
    for (int i = 0; i < len; i++) {
        if (text[i] < '0' || text[i] > '9') mode = MODE_ALNUM;
        if (alnumIndex(text[i]) < 0) return MODE_BYTE;
    }
    return mode;
}

static int dataBits(int mode, int len)
{
    switch (mode) {
    case MODE_NUMERIC: return len / 3 * 10 + (len % 3 == 0 ? 0 : len % 3 == 1 ? 4 : 7);
    case MODE_ALNUM:   return len / 2 * 11 + len % 2 * 6;
    default:           return len * 8;
    }
}

static int countBits(int mode, int ver)
{
    static const int bits[3][3] = { { 10, 12, 14 }, { 9, 11, 13 }, { 8, 16, 16 } };
    return bits[mode][ver <= 9 ? 0 : ver <= 26 ? 1 : 2];
}

static int encodeData(const uint8_t *text, int len, int ecl, int *outVer, uint8_t *data)
{
    static const int MODE_INDICATOR[3] = { 0x1, 0x2, 0x4 };
    int mode = pickMode(text, len), ver;

    for (ver = 1; ver <= MAX_VER; ver++)
        if (4 + countBits(mode, ver) + dataBits(mode, len) <= dataCodewords(ver, ecl) * 8) break;
    if (ver > MAX_VER) return 0;

    int cap = dataCodewords(ver, ecl) * 8, nbits = 0;
    memset(data, 0, MAX_CODEWORDS);
    appendBits(data, &nbits, MODE_INDICATOR[mode], 4);
    appendBits(data, &nbits, (unsigned)len, countBits(mode, ver));

    if (mode == MODE_NUMERIC) {
        for (int i = 0; i < len; i += 3) {
            int n = len - i < 3 ? len - i : 3, v = 0;
            for (int k = 0; k < n; k++) v = v * 10 + (text[i + k] - '0');
            appendBits(data, &nbits, v, n * 3 + 1);
        }
    } else if (mode == MODE_ALNUM) {
        for (int i = 0; i < len; i += 2) {
            if (len - i >= 2)
                appendBits(data, &nbits, alnumIndex(text[i]) * 45 + alnumIndex(text[i + 1]), 11);
            else
                appendBits(data, &nbits, alnumIndex(text[i]), 6);
        }
    } else {
        for (int i = 0; i < len; i++) appendBits(data, &nbits, text[i], 8);
    }

    nbits += (cap - nbits < 4) ? cap - nbits : 4;
    nbits = (nbits + 7) & ~7;
    for (int pad = 0xEC; nbits < cap; pad ^= 0xEC ^ 0x11, nbits += 8)
        data[nbits >> 3] = (uint8_t)pad;

    *outVer = ver;
    return 1;
}

static void addEccAndInterleave(const uint8_t *data, int ver, int ecl, uint8_t *result)
{
    int numBlocks = NUM_BLOCKS[ecl][ver];
    int eccLen    = ECC_PER_BLOCK[ecl][ver];
    int raw       = rawDataModules(ver) / 8;
    int numShort  = numBlocks - raw % numBlocks;
    int shortLen  = raw / numBlocks;

    uint8_t div[30];
    uint8_t ecc[MAX_BLOCKS][30];
    const uint8_t *dat[MAX_BLOCKS];
    int datLen[MAX_BLOCKS];

    rsDivisor(eccLen, div);
    for (int i = 0, k = 0; i < numBlocks; i++) {
        datLen[i] = shortLen - eccLen + (i < numShort ? 0 : 1);
        dat[i] = data + k;
        k += datLen[i];
        rsRemainder(dat[i], datLen[i], div, eccLen, ecc[i]);
    }

    int idx = 0;
    for (int i = 0; i < shortLen - eccLen + 1; i++)
        for (int j = 0; j < numBlocks; j++)
            if (i < datLen[j]) result[idx++] = dat[j][i];
    for (int i = 0; i < eccLen; i++)
        for (int j = 0; j < numBlocks; j++)
            result[idx++] = ecc[j][i];
}

/* ---------- matrix drawing ---------- */

static void setFn(int x, int y, int dark)
{
    mod[y][x] = (uint8_t)dark;
    isFn[y][x] = 1;
}

static void drawFinder(int cx, int cy)
{
    for (int dy = -4; dy <= 4; dy++)
        for (int dx = -4; dx <= 4; dx++) {
            int dist = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
            int x = cx + dx, y = cy + dy;
            if (x >= 0 && x < size && y >= 0 && y < size)
                setFn(x, y, dist != 2 && dist != 4);
        }
}

static void drawAlignment(int cx, int cy)
{
    for (int dy = -2; dy <= 2; dy++)
        for (int dx = -2; dx <= 2; dx++) {
            int dist = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
            setFn(cx + dx, cy + dy, dist != 1);
        }
}

static void drawFormat(int ecl, int mask)
{
    int data = (ECC_FORMAT_BITS[ecl] << 3) | mask, rem = data;
    for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    int bits = ((data << 10) | rem) ^ 0x5412;

    for (int i = 0; i <= 5; i++) setFn(8, i, (bits >> i) & 1);
    setFn(8, 7, (bits >> 6) & 1);
    setFn(8, 8, (bits >> 7) & 1);
    setFn(7, 8, (bits >> 8) & 1);
    for (int i = 9; i < 15; i++) setFn(14 - i, 8, (bits >> i) & 1);

    for (int i = 0; i < 8; i++) setFn(size - 1 - i, 8, (bits >> i) & 1);
    for (int i = 8; i < 15; i++) setFn(8, size - 15 + i, (bits >> i) & 1);
    setFn(8, size - 8, 1);
}

static void drawFunctionPatterns(int ver, int ecl)
{
    memset(isFn, 0, sizeof isFn);

    for (int i = 0; i < size; i++) {
        setFn(6, i, i % 2 == 0);
        setFn(i, 6, i % 2 == 0);
    }
    drawFinder(3, 3);
    drawFinder(size - 4, 3);
    drawFinder(3, size - 4);

    if (ver > 1) {
        int n = ver / 7 + 2, pos[7];
        int step = ver == 32 ? 26 : (ver * 4 + n * 2 + 1) / (n * 2 - 2) * 2;
        pos[0] = 6;
        for (int i = n - 1, p = size - 7; i >= 1; i--, p -= step) pos[i] = p;
        for (int i = 0; i < n; i++)
            for (int j = 0; j < n; j++)
                if (!((i == 0 && j == 0) || (i == 0 && j == n - 1) || (i == n - 1 && j == 0)))
                    drawAlignment(pos[i], pos[j]);
    }

    drawFormat(ecl, 0);

    if (ver >= 7) {
        int rem = ver;
        for (int i = 0; i < 12; i++) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
        int bits = (ver << 12) | rem;
        for (int i = 0; i < 18; i++) {
            int a = size - 11 + i % 3, b = i / 3;
            setFn(a, b, (bits >> i) & 1);
            setFn(b, a, (bits >> i) & 1);
        }
    }
}

static void drawCodewords(const uint8_t *data, int ver)
{
    int total = rawDataModules(ver) / 8 * 8, i = 0;
    for (int right = size - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int vert = 0; vert < size; vert++)
            for (int j = 0; j < 2; j++) {
                int x = right - j;
                int upward = ((right + 1) & 2) == 0;
                int y = upward ? size - 1 - vert : vert;
                if (!isFn[y][x] && i < total) {
                    mod[y][x] = (data[i >> 3] >> (7 - (i & 7))) & 1;
                    i++;
                }
            }
    }
}

static void applyMask(int mask)
{
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            int inv;
            switch (mask) {
            case 0:  inv = (x + y) % 2 == 0; break;
            case 1:  inv = y % 2 == 0; break;
            case 2:  inv = x % 3 == 0; break;
            case 3:  inv = (x + y) % 3 == 0; break;
            case 4:  inv = (x / 3 + y / 2) % 2 == 0; break;
            case 5:  inv = x * y % 2 + x * y % 3 == 0; break;
            case 6:  inv = (x * y % 2 + x * y % 3) % 2 == 0; break;
            default: inv = ((x + y) % 2 + x * y % 3) % 2 == 0; break;
            }
            if (inv && !isFn[y][x]) mod[y][x] ^= 1;
        }
}

/* ---------- penalty used to choose the mask ---------- */

static int cell(int dir, int a, int b)
{
    return dir == 0 ? mod[a][b] : mod[b][a];
}

static int lightOrOutside(int dir, int a, int b)
{
    return b < 0 || b >= size || !cell(dir, a, b);
}

static int penalty(void)
{
    int res = 0;

    for (int dir = 0; dir < 2; dir++)
        for (int a = 0; a < size; a++) {
            int run = 1;
            for (int b = 1; b <= size; b++) {
                if (b < size && cell(dir, a, b) == cell(dir, a, b - 1)) {
                    run++;
                } else {
                    if (run >= 5) res += 3 + run - 5;
                    run = 1;
                }
            }
            for (int b = 0; b + 7 <= size; b++) {
                if (cell(dir, a, b) && !cell(dir, a, b + 1) && cell(dir, a, b + 2) &&
                    cell(dir, a, b + 3) && cell(dir, a, b + 4) && !cell(dir, a, b + 5) &&
                    cell(dir, a, b + 6)) {
                    int before = 1, after = 1;
                    for (int k = 1; k <= 4; k++) {
                        before &= lightOrOutside(dir, a, b - k);
                        after  &= lightOrOutside(dir, a, b + 6 + k);
                    }
                    res += 40 * (before + after);
                }
            }
        }

    for (int y = 0; y < size - 1; y++)
        for (int x = 0; x < size - 1; x++) {
            int c = mod[y][x];
            if (c == mod[y][x + 1] && c == mod[y + 1][x] && c == mod[y + 1][x + 1]) res += 3;
        }

    int dark = 0, total = size * size;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) dark += mod[y][x];
    res += ((abs(dark * 20 - total * 10) + total - 1) / total - 1) * 10;

    return res;
}

/* ---------- generation and output ---------- */

static void buildMatrix(const uint8_t *text, int len, int ecl, int *verOut, int *ok)
{
    static uint8_t data[MAX_CODEWORDS], all[MAX_CODEWORDS];
    int ver;

    *ok = encodeData(text, len, ecl, &ver, data);
    if (!*ok) return;

    size = ver * 4 + 17;
    memset(mod, 0, sizeof mod);
    addEccAndInterleave(data, ver, ecl, all);
    drawFunctionPatterns(ver, ecl);
    drawCodewords(all, ver);

    int best = 0, bestPenalty = 0x7FFFFFFF;
    for (int m = 0; m < 8; m++) {
        applyMask(m);
        drawFormat(ecl, m);
        int p = penalty();
        if (p < bestPenalty) { bestPenalty = p; best = m; }
        applyMask(m);
    }
    applyMask(best);
    drawFormat(ecl, best);
    *verOut = ver;
}

static void render(int border, int invert)
{
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode, n;
    int isConsole = GetConsoleMode(out, &mode);
    int total = size + 2 * border;
    wchar_t *wline = malloc((total * 2 + 3) * sizeof(wchar_t));
    char *bline = malloc(total * 2 + 3);

    if (isConsole) {
        CONSOLE_SCREEN_BUFFER_INFO csbi;
        if (GetConsoleScreenBufferInfo(out, &csbi)) {
            int cols = csbi.srWindow.Right - csbi.srWindow.Left + 1;
            int rows = csbi.srWindow.Bottom - csbi.srWindow.Top + 1;
            if (total * 2 > cols || total > rows)
                writeUtf8(GetStdHandle(STD_ERROR_HANDLE),
                          "qrc: warning: the QR Code is larger than the terminal window; "
                          "enlarge the window or reduce the text/border (-b).\r\n");
        }
    }

    for (int y = -border; y < size + border; y++) {
        int k = 0;
        for (int x = -border; x < size + border; x++) {
            int dark = x >= 0 && x < size && y >= 0 && y < size && mod[y][x];
            int full = (dark == invert);
            for (int r = 0; r < 2; r++, k++) {
                wline[k] = full ? 0x2588 : L' ';
                bline[k] = full ? (char)219 : ' ';
            }
        }
        wline[k] = L'\r'; wline[k + 1] = L'\n';
        bline[k] = '\r';  bline[k + 1] = '\n';
        if (isConsole) WriteConsoleW(out, wline, k + 2, &n, NULL);
        else           WriteFile(out, bline, k + 2, &n, NULL);
    }
    free(wline);
    free(bline);
}

/* ---------- input ---------- */

static int appendArg(char *text, int *len, const wchar_t *w, int addSpace)
{
    char tmp[MAX_INPUT * 4 + 4];
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, tmp, sizeof tmp, NULL, NULL);
    if (n <= 0) return 0;
    n--;
    if (*len + n + addSpace > MAX_INPUT) return 0;
    if (addSpace) text[(*len)++] = ' ';
    memcpy(text + *len, tmp, n);
    *len += n;
    return 1;
}

static int readStdin(char *text, int *len)
{
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD got;
    while (ReadFile(in, text + *len, MAX_INPUT + 1 - *len, &got, NULL) && got > 0) {
        *len += (int)got;
        if (*len > MAX_INPUT) return 0;
    }
    while (*len > 0 && (text[*len - 1] == '\n' || text[*len - 1] == '\r')) (*len)--;
    return 1;
}

int wmain(int argc, wchar_t **argv)
{
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    static char text[MAX_INPUT + 1];
    int len = 0, ecl = ECC_M, border = 4, invert = 0, haveText = 0, i = 1;

    for (; i < argc; i++) {
        const wchar_t *a = argv[i];
        if (a[0] != L'-' || a[1] == 0) break;
        if (!wcscmp(a, L"--")) { i++; break; }
        if (!wcscmp(a, L"-h") || !wcscmp(a, L"--help") || !wcscmp(a, L"/?")) {
            usage(out);
            return 0;
        } else if (!wcscmp(a, L"-i")) {
            invert = 1;
        } else if (!wcscmp(a, L"-e")) {
            if (++i >= argc || argv[i][1] != 0) return fail("option -e expects L, M, Q or H");
            switch (argv[i][0] | 0x20) {
            case 'l': ecl = ECC_L; break;
            case 'm': ecl = ECC_M; break;
            case 'q': ecl = ECC_Q; break;
            case 'h': ecl = ECC_H; break;
            default:  return fail("option -e expects L, M, Q or H");
            }
        } else if (!wcscmp(a, L"-b")) {
            wchar_t *end;
            if (++i >= argc) return fail("option -b expects a number");
            border = (int)wcstol(argv[i], &end, 10);
            if (*end || border < 0 || border > 20) return fail("border must be between 0 and 20");
        } else {
            return fail("unknown option (use -h for help)");
        }
    }

    for (; i < argc; i++) {
        if (!appendArg(text, &len, argv[i], haveText)) return fail("text too large");
        haveText = 1;
    }

    if (!haveText) {
        if (GetFileType(GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_CHAR) {
            usage(GetStdHandle(STD_ERROR_HANDLE));
            return 1;
        }
        if (!readStdin(text, &len)) return fail("text too large");
    }
    if (len == 0) return fail("no text given");

    int ver, ok;
    buildMatrix((const uint8_t *)text, len, ecl, &ver, &ok);
    if (!ok) return fail("text too large for a QR Code at this error correction level (try -e L)");

    render(border, invert);
    return 0;
}
