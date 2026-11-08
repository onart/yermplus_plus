#include "yr_ui_values.h"

#include <cmath>

namespace yr::ui {

    std::string_view Values::nextWord(std::string_view s, size_t* pos) {
        size_t i = *pos;
        while (i < s.size() && isSpace(s[i])) { ++i; }
        size_t j = i;
        while (j < s.size() && !isSpace(s[j])) { ++j; }
        *pos = j;
        return s.substr(i, j - i);
    }

    bool Values::parseFloat(std::string_view w, float* out) {
        size_t i = 0;
        bool negative = false;
        if (i < w.size() && (w[i] == '+' || w[i] == '-')) { negative = w[i] == '-'; ++i; }
        double v = 0.0;
        bool digits = false;
        while (i < w.size() && w[i] >= '0' && w[i] <= '9') { v = v * 10.0 + (w[i] - '0'); ++i; digits = true; }
        if (i < w.size() && w[i] == '.') {
            ++i;
            double scale = 0.1;
            while (i < w.size() && w[i] >= '0' && w[i] <= '9') { v += (w[i] - '0') * scale; scale *= 0.1; ++i; digits = true; }
        }
        if (!digits) { return false; }
        if (i < w.size() && (w[i] == 'e' || w[i] == 'E')) {
            ++i;
            bool expNegative = false;
            if (i < w.size() && (w[i] == '+' || w[i] == '-')) { expNegative = w[i] == '-'; ++i; }
            int e = 0;
            bool expDigits = false;
            while (i < w.size() && w[i] >= '0' && w[i] <= '9') { if (e < 1000) { e = e * 10 + (w[i] - '0'); } ++i; expDigits = true; }
            if (!expDigits) { return false; }
            v *= std::pow(10.0, expNegative ? -e : e);
        }
        if (i != w.size()) { return false; }
        const float f = float(negative ? -v : v);
        if (!std::isfinite(f)) { return false; }
        *out = f;
        return true;
    }

    int Values::parseFloats(std::string_view s, float* out, int max) {
        size_t pos = 0;
        int n = 0;
        for (;;) {
            const std::string_view w = nextWord(s, &pos);
            if (w.empty()) { return n; }
            if (n >= max) { return -1; }
            if (!parseFloat(w, &out[n])) { return -1; }
            ++n;
        }
    }

    bool Values::parseColor(std::string_view s, float* rgba) {
        if (s.size() != 7 && s.size() != 9) { return false; }
        if (s[0] != '#') { return false; }
        uint32_t c[4] = { 0, 0, 0, 255 };
        for (size_t k = 0; k + 1 < s.size(); k += 2) {
            uint32_t v = 0;
            for (size_t d = 1 + k; d < 3 + k; ++d) {
                const char h = s[d];
                uint32_t x;
                if (h >= '0' && h <= '9') { x = uint32_t(h - '0'); }
                else if (h >= 'a' && h <= 'f') { x = uint32_t(h - 'a' + 10); }
                else if (h >= 'A' && h <= 'F') { x = uint32_t(h - 'A' + 10); }
                else { return false; }
                v = v * 16 + x;
            }
            c[k / 2] = v;
        }
        for (int i = 0; i < 4; ++i) { rgba[i] = float(c[i]) / 255.0f; }
        return true;
    }
}
