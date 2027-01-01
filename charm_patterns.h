#pragma once

// Charm patterns ("Charm Template" in CS2), 8 December 2026.
//
// Every CS2 charm carries a pattern number from 0 to 100000. CS2's own charm
// materials turn it into colour settings: S = pattern / 100000 goes through a
// small sum per setting (hue shift, saturation, brightness, contrast, where a
// pattern sheet sits), the same sums for every copy of that charm. Butane
// Buddy's liquid goes red, yellow, green, blue, purple and pink across the
// range; Lil' SAS's eyes change colour; Baby Karat goes from bronze to gold.
//
// The sums were read out of CS2's compiled materials and are kept in models/weapons/charms/patterns.txt
// in csgo\charms_cs2_patterns_dir.vpk, one block per material:
//
//     material models/weapons/charms/kc_db_lighter liquid height,mask
//     liquid 0.8 0.078431 0.188235 2
//     expr g_flLiquidColorHueShift 0 320 S lerp
//     expr g_flLiquidLevelHeight 0.45 0.8 S 100 * frac lerp
//     end
//
// "expr" sums are in reverse Polish order (numbers, S, then the operators and
// functions CS2's material sums use). "const" lines are settings the material
// has fixed. Each material with maps has <name>.cspm next to it: the tint mask
// (where the colour change applies), for Butane Buddy the height of each
// texel on the vial, and for Diner Dog and Lil' Teacup the colour without its
// pattern sheet plus the sheet itself.
//
// The launcher's Sticker studio does the same sums (ui/src/components/
// itemPreview/charmPatterns.ts), so what a player picks is what the game draws.
// Nothing here depends on the game: tools/run_charm_patterns_tests.sh checks it.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace CharmPatterns
{

constexpr uint32_t kMaxPattern = 100000;

struct Recipe
{
    std::string material;            // "models/weapons/charms/kc_db_lighter", lower case
    bool liquid = false;             // Butane Buddy's vial (csgo_simple_liquid), else csgo_weapon
    bool detailMasked = false;       // the pattern sheet only where the tint mask is
    std::vector<std::string> maps;   // what its .cspm holds: mask, height, detail, base
    float liquidColor[3] = { 1.0f, 0.0f, 0.0f };
    float liquidBrightness = 1.0f;
    std::vector<std::pair<std::string, double>> consts;
    std::vector<std::pair<std::string, std::vector<std::string>>> exprs;

    bool HasMap(const char *name) const
    {
        return std::find(maps.begin(), maps.end(), name) != maps.end();
    }
    // whether the pattern changes anything (else one look for every copy)
    bool Seeded() const { return !exprs.empty(); }
};

inline std::string Lower(std::string s)
{
    for (char &c : s)
    {
        c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    }
    return s;
}

inline std::vector<std::string> Words(const std::string &line)
{
    std::vector<std::string> out;
    size_t i = 0;
    while (i < line.size())
    {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r'))
            i++;
        size_t j = i;
        while (j < line.size() && line[j] != ' ' && line[j] != '\t' && line[j] != '\r')
            j++;
        if (j > i)
            out.push_back(line.substr(i, j - i));
        i = j;
    }
    return out;
}

// patterns.txt -> recipes keyed by material name (lower case)
inline bool Parse(const std::string &text, std::unordered_map<std::string, Recipe> &out)
{
    out.clear();
    Recipe current;
    bool open = false;
    size_t at = 0;
    while (at < text.size())
    {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
            end = text.size();
        const std::vector<std::string> w = Words(text.substr(at, end - at));
        at = end + 1;
        if (w.empty() || w[0].compare(0, 2, "//") == 0)
            continue;
        if (w[0] == "material" && w.size() >= 3)
        {
            current = Recipe{};
            current.material = Lower(w[1]);
            current.liquid = w[2] == "liquid";
            if (w.size() >= 4 && w[3] != "-")
            {
                size_t s = 0;
                while (s <= w[3].size())
                {
                    size_t c = w[3].find(',', s);
                    if (c == std::string::npos)
                        c = w[3].size();
                    if (c > s)
                        current.maps.push_back(w[3].substr(s, c - s));
                    s = c + 1;
                }
            }
            open = true;
        }
        else if (!open)
        {
            continue;
        }
        else if (w[0] == "liquid" && w.size() >= 5)
        {
            for (int k = 0; k < 3; k++)
                current.liquidColor[k] = static_cast<float>(std::atof(w[1 + k].c_str()));
            current.liquidBrightness = static_cast<float>(std::atof(w[4].c_str()));
        }
        else if (w[0] == "detailmasked" && w.size() >= 2)
        {
            current.detailMasked = w[1] == "1";
        }
        else if (w[0] == "const" && w.size() >= 3)
        {
            current.consts.emplace_back(w[1], std::atof(w[2].c_str()));
        }
        else if (w[0] == "expr" && w.size() >= 3)
        {
            current.exprs.emplace_back(w[1], std::vector<std::string>(w.begin() + 2, w.end()));
        }
        else if (w[0] == "end")
        {
            out[current.material] = current;
            open = false;
        }
    }
    return !out.empty();
}

// One sum, S = pattern / 100000. Unknown words count as 0.
inline double Eval(const std::vector<std::string> &tokens, double S)
{
    double st[64];
    int n = 0;
    auto pop = [&]() { return n > 0 ? st[--n] : 0.0; };
    auto push = [&](double v) {
        if (n < 64)
            st[n++] = v;
    };
    for (const std::string &t : tokens)
    {
        if (t == "S")
        {
            push(S);
            continue;
        }
        const char c = t.empty() ? 0 : t[0];
        if ((c >= '0' && c <= '9') || c == '.' || (c == '-' && t.size() > 1))
        {
            push(std::atof(t.c_str()));
            continue;
        }
        if (t == "+" || t == "-" || t == "*" || t == "/" || t == "%" || t == "==" || t == "!=" || t == ">" ||
            t == ">=" || t == "<" || t == "<=" || t == "pow" || t == "min" || t == "max" || t == "step")
        {
            const double b = pop(), a = pop();
            double r = 0.0;
            if (t == "+") r = a + b;
            else if (t == "-") r = a - b;
            else if (t == "*") r = a * b;
            else if (t == "/") r = b != 0.0 ? a / b : 0.0;
            else if (t == "%") r = b != 0.0 ? std::fmod(a, b) : 0.0;
            else if (t == "==") r = a == b ? 1.0 : 0.0;
            else if (t == "!=") r = a != b ? 1.0 : 0.0;
            else if (t == ">") r = a > b ? 1.0 : 0.0;
            else if (t == ">=") r = a >= b ? 1.0 : 0.0;
            else if (t == "<") r = a < b ? 1.0 : 0.0;
            else if (t == "<=") r = a <= b ? 1.0 : 0.0;
            else if (t == "pow") r = (a == 0.0 && b < 0.0) ? 0.0 : std::pow(std::fabs(a), b);
            else if (t == "min") r = (std::min)(a, b);
            else if (t == "max") r = (std::max)(a, b);
            else r = b >= a ? 1.0 : 0.0; // step(edge, x)
            push(r);
            continue;
        }
        if (t == "lerp" || t == "clamp" || t == "smoothstep")
        {
            const double z = pop(), b = pop(), a = pop();
            if (t == "lerp")
                push(a + (b - a) * z);
            else if (t == "clamp")
                push((std::min)((std::max)(a, b), z));
            else
            {
                double x = b != a ? (z - a) / (b - a) : 0.0;
                x = (std::min)((std::max)(x, 0.0), 1.0);
                push(x * x * (3.0 - 2.0 * x));
            }
            continue;
        }
        const double a = pop();
        if (t == "neg") push(-a);
        else if (t == "frac") push(a - std::floor(a));
        else if (t == "sin") push(std::sin(a));
        else if (t == "cos") push(std::cos(a));
        else if (t == "abs") push(std::fabs(a));
        else if (t == "floor") push(std::floor(a));
        else if (t == "ceil") push(std::ceil(a));
        else if (t == "saturate") push((std::min)((std::max)(a, 0.0), 1.0));
        else if (t == "sqrt") push(std::sqrt((std::max)(a, 0.0)));
        else if (t == "sign") push(a > 0.0 ? 1.0 : (a < 0.0 ? -1.0 : 0.0));
        else if (t == "exp") push(std::exp(a));
        else if (t == "sqr") push(a * a);
        else push(0.0);
    }
    return n > 0 ? st[n - 1] : 0.0;
}

// What a pattern gives, with CS2's own defaults for anything the material leaves alone.
struct Values
{
    double hue = 0.0, saturation = 1.0, brightness = 1.0, contrast = 1.0;
    double detailScaleX = 1.0, detailScaleY = 1.0, detailOffsetX = 0.0, detailOffsetY = 0.0, detailRotation = 0.0;
    double liquidHue = 0.0, liquidLevel = 0.5;
};

inline void Set(Values &v, const std::string &name, double value)
{
    if (name == "g_fHueShift") v.hue = value;
    else if (name == "g_fSaturation") v.saturation = value;
    else if (name == "g_fBrightness") v.brightness = value;
    else if (name == "g_fContrast") v.contrast = value;
    else if (name == "g_vDetailTexCoordScale.x") v.detailScaleX = value;
    else if (name == "g_vDetailTexCoordScale.y") v.detailScaleY = value;
    else if (name == "g_vDetailTexCoordOffset.x") v.detailOffsetX = value;
    else if (name == "g_vDetailTexCoordOffset.y") v.detailOffsetY = value;
    else if (name == "g_flDetailTexCoordRotation") v.detailRotation = value;
    else if (name == "g_flLiquidColorHueShift") v.liquidHue = value;
    else if (name == "g_flLiquidLevelHeight") v.liquidLevel = value;
}

inline Values Evaluate(const Recipe &recipe, uint32_t pattern)
{
    const double S = static_cast<double>((std::min)(pattern, kMaxPattern)) / static_cast<double>(kMaxPattern);
    Values v;
    for (const auto &c : recipe.consts)
        Set(v, c.first, c.second);
    for (const auto &e : recipe.exprs)
        Set(v, e.first, Eval(e.second, S));
    return v;
}

// A map from a .cspm: one or three bytes a texel.
struct Map
{
    int width = 0, height = 0, channels = 0;
    std::vector<uint8_t> texels;

    // nearest texel at (u, v) in 0..1, channel c
    uint8_t At(float u, float v, int c = 0) const
    {
        if (texels.empty())
            return 0;
        int x = static_cast<int>(u * static_cast<float>(width));
        int y = static_cast<int>(v * static_cast<float>(height));
        x = ((x % width) + width) % width;
        y = ((y % height) + height) % height;
        return texels[(static_cast<size_t>(y) * width + x) * channels + (std::min)(c, channels - 1)];
    }
};

//     "CSPM", version 1, count, then per map: tag (8 bytes, space padded),
//     width, height, channels, then width * height * channels bytes
inline bool ReadMaps(const std::vector<uint8_t> &file, std::unordered_map<std::string, Map> &out)
{
    out.clear();
    if (file.size() < 12 || memcmp(file.data(), "CSPM", 4) != 0)
        return false;
    auto u32 = [&](size_t at) {
        uint32_t v;
        memcpy(&v, file.data() + at, 4);
        return v;
    };
    if (u32(4) != 1)
        return false;
    const uint32_t count = u32(8);
    size_t at = 12;
    for (uint32_t i = 0; i < count && i < 8; i++)
    {
        if (at + 20 > file.size())
            return false;
        std::string tag(reinterpret_cast<const char *>(file.data() + at), 8);
        while (!tag.empty() && tag.back() == ' ')
            tag.pop_back();
        Map map;
        map.width = static_cast<int>(u32(at + 8));
        map.height = static_cast<int>(u32(at + 12));
        map.channels = static_cast<int>(u32(at + 16));
        at += 20;
        if (map.width <= 0 || map.height <= 0 || map.width > 4096 || map.height > 4096 || map.channels < 1 ||
            map.channels > 4)
            return false;
        const size_t bytes = static_cast<size_t>(map.width) * map.height * map.channels;
        if (at + bytes > file.size())
            return false;
        map.texels.assign(file.begin() + static_cast<std::ptrdiff_t>(at),
                          file.begin() + static_cast<std::ptrdiff_t>(at + bytes));
        at += bytes;
        out[tag] = std::move(map);
    }
    return true;
}

// sRGB <-> linear, as the GPU does when it reads an sRGB texture: CS2's
// material settings work on the linear colour.
inline float ToLinear(float c)
{
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
inline float ToSrgb(float c)
{
    c = (std::min)((std::max)(c, 0.0f), 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

// Hue turned by `degrees` about the grey axis (red towards yellow and green for a positive turn).
inline void HueMatrix(double degrees, float m[9])
{
    const double a = degrees * 3.14159265358979323846 / 180.0;
    const double c = std::cos(a), s = std::sin(a), k = 1.0 / 3.0, q = std::sqrt(k);
    const double d[9] = { c + (1 - c) * k, k * (1 - c) - q * s, k * (1 - c) + q * s,
                          k * (1 - c) + q * s, c + k * (1 - c), k * (1 - c) - q * s,
                          k * (1 - c) - q * s, k * (1 - c) + q * s, c + k * (1 - c) };
    for (int i = 0; i < 9; i++)
        m[i] = static_cast<float>(d[i]);
}

// The pattern applied to a picture: `rgba` is size x size texels, R G B A
// order, the material's own colour picture (CS2's colour with its shading
// baked in). For Diner Dog and Lil' Teacup the picture is replaced by the
// .cspm's colour without the pattern sheet, and the sheet laid on where the
// pattern puts it.
inline void Apply(const Recipe &recipe, const Values &v, const std::unordered_map<std::string, Map> &maps,
                  std::vector<uint8_t> &rgba, int size)
{
    if (size <= 0 || rgba.size() < static_cast<size_t>(size) * size * 4)
        return;
    static float s_lin[256];
    static bool s_ready = false;
    if (!s_ready)
    {
        for (int i = 0; i < 256; i++)
            s_lin[i] = ToLinear(static_cast<float>(i) / 255.0f);
        s_ready = true;
    }
    auto mapOf = [&](const char *tag) -> const Map * {
        const auto it = maps.find(tag);
        return it != maps.end() && !it->second.texels.empty() ? &it->second : nullptr;
    };
    const Map *mask = mapOf("mask");
    const float inv = 1.0f / static_cast<float>(size);

    if (recipe.liquid)
    {
        const Map *height = mapOf("height");
        if (!mask || !height)
            return;
        float m[9];
        HueMatrix(v.liquidHue, m);
        const float gain = (std::min)(recipe.liquidBrightness, 1.6f) * 0.75f;
        float lc[3];
        for (int k = 0; k < 3; k++)
        {
            const float r = m[k * 3] * recipe.liquidColor[0] + m[k * 3 + 1] * recipe.liquidColor[1] +
                            m[k * 3 + 2] * recipe.liquidColor[2];
            lc[k] = (std::min)((std::max)(r * gain, 0.0f), 1.0f) * 255.0f;
        }
        const float level = static_cast<float>(v.liquidLevel) * 255.0f;
        for (int y = 0; y < size; y++)
        {
            for (int x = 0; x < size; x++)
            {
                const float u = (static_cast<float>(x) + 0.5f) * inv, w = (static_cast<float>(y) + 0.5f) * inv;
                const float inside = mask->At(u, w) / 255.0f;
                if (inside <= 0.0f || static_cast<float>(height->At(u, w)) > level)
                    continue;
                const float f = 0.85f * inside;
                uint8_t *p = &rgba[(static_cast<size_t>(y) * size + x) * 4];
                for (int k = 0; k < 3; k++)
                    p[k] = static_cast<uint8_t>(std::lround(p[k] * (1.0f - f) + lc[k] * f));
                // the liquid is thicker than the empty glass
                p[3] = static_cast<uint8_t>(std::lround(p[3] + (230.0f - p[3]) * inside));
            }
        }
        return;
    }

    // the pattern sheet (Diner Dog, Lil' Teacup)
    const Map *detail = mapOf("detail");
    const Map *base = mapOf("base");
    if (detail && base)
    {
        const double rot = v.detailRotation * 3.14159265358979323846 / 180.0;
        const float cr = static_cast<float>(std::cos(rot)), sr = static_cast<float>(std::sin(rot));
        for (int y = 0; y < size; y++)
        {
            for (int x = 0; x < size; x++)
            {
                const float u = (static_cast<float>(x) + 0.5f) * inv, w = (static_cast<float>(y) + 0.5f) * inv;
                const float cu = u - 0.5f, cw = w - 0.5f;
                const float du = (cu * cr - cw * sr) * static_cast<float>(v.detailScaleX) + 0.5f +
                                 static_cast<float>(v.detailOffsetX);
                const float dv = (cu * sr + cw * cr) * static_cast<float>(v.detailScaleY) + 0.5f +
                                 static_cast<float>(v.detailOffsetY);
                const float dm = recipe.detailMasked && mask ? mask->At(u, w) / 255.0f : 1.0f;
                uint8_t *p = &rgba[(static_cast<size_t>(y) * size + x) * 4];
                for (int k = 0; k < 3; k++)
                {
                    const float colour = base->At(u, w, k);
                    const float d = detail->At(du - std::floor(du), dv - std::floor(dv), k) / 255.0f;
                    const float out = colour * (1.0f + (d * 2.0f - 1.0f) * dm);
                    p[k] = static_cast<uint8_t>((std::min)((std::max)(out, 0.0f), 255.0f));
                }
                if (base->channels >= 4)
                    p[3] = base->At(u, w, 3);
            }
        }
    }

    const bool adjust = v.hue != 0.0 || v.saturation != 1.0 || v.brightness != 1.0 || v.contrast != 1.0;
    if (!adjust)
        return;
    float m[9];
    HueMatrix(v.hue, m);
    const bool turn = v.hue != 0.0;
    const float sat = static_cast<float>(v.saturation), con = static_cast<float>(v.contrast),
                bri = static_cast<float>(v.brightness);
    const bool useMask = mask && recipe.HasMap("mask");
    for (int y = 0; y < size; y++)
    {
        for (int x = 0; x < size; x++)
        {
            const float u = (static_cast<float>(x) + 0.5f) * inv, w = (static_cast<float>(y) + 0.5f) * inv;
            const float f = useMask ? mask->At(u, w) / 255.0f : 1.0f;
            if (f <= 0.0f)
                continue;
            uint8_t *p = &rgba[(static_cast<size_t>(y) * size + x) * 4];
            float c[3] = { s_lin[p[0]], s_lin[p[1]], s_lin[p[2]] };
            if (turn)
            {
                const float r = m[0] * c[0] + m[1] * c[1] + m[2] * c[2];
                const float g = m[3] * c[0] + m[4] * c[1] + m[5] * c[2];
                const float b = m[6] * c[0] + m[7] * c[1] + m[8] * c[2];
                c[0] = r;
                c[1] = g;
                c[2] = b;
            }
            if (sat != 1.0f)
            {
                const float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
                for (float &k : c)
                    k = l + (k - l) * sat;
            }
            if (con != 1.0f)
                for (float &k : c)
                    k = (k - 0.5f) * con + 0.5f;
            if (bri != 1.0f)
                for (float &k : c)
                    k *= bri;
            for (int k = 0; k < 3; k++)
            {
                const float adjusted = ToSrgb((std::min)((std::max)(c[k], 0.0f), 1.0f)) * 255.0f;
                p[k] = static_cast<uint8_t>(std::lround(p[k] * (1.0f - f) + adjusted * f));
            }
        }
    }
}

} // namespace CharmPatterns
