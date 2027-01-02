/*
 * G'MIC native GTK 3 plug-in for GIMP 3.2.8 on Android Tablets.
 * Powered by genuine upstream libgmic (GREYC's Magic for Image Computing).
 *
 * Licensed under GNU General Public License v3.0 (GPL-3.0).
 */

#include <libgimp/gimp.h>
#include <libgimp/gimpui.h>
#include <gegl.h>
#include <gtk/gtk.h>
#include <gdk-pixbuf/gdk-pixbuf.h>

#include <gmic.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace gmic_library;

namespace {

constexpr const char *kPlugInProc = "plug-in-gmic-gtk";
constexpr int kPreviewMaxDim = 340;

enum class ParamKind {
    Float,
    Int,
    Bool,
    Choice,
    Color,
    Text,
    Value,
    Note,
    Separator
};

struct FilterParam {
    ParamKind kind = ParamKind::Note;
    std::string label;
    double defVal = 0.0;
    double minVal = 0.0;
    double maxVal = 100.0;
    bool boolVal = false;
    int choiceIdx = 0;
    std::vector<std::string> choices;
    int colorRgba[4] = {255, 255, 255, 255};
    bool hasAlpha = false;
    std::string textVal;
    std::string rawValue;

    // Live runtime values
    double curNum = 0.0;
    bool curBool = false;
    int curChoice = 0;
    int curRgba[4] = {255, 255, 255, 255};
    std::string curText;

    void resetToDefault() {
        curNum = defVal;
        curBool = boolVal;
        curChoice = choiceIdx;
        for (int i = 0; i < 4; ++i) curRgba[i] = colorRgba[i];
        curText = textVal;
    }
};

struct GmicFilter {
    std::string category;
    std::string name;
    std::string command;
    std::string previewCommand;
    std::vector<FilterParam> params;
};

static std::string trim(const std::string &s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

static std::string stripHtmlTags(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    bool inTag = false;
    for (char c : s) {
        if (c == '<') { inTag = true; continue; }
        if (c == '>') { inTag = false; continue; }
        if (!inTag) out.push_back(c);
    }
    // Replace common HTML entities
    auto replaceAll = [&](const std::string &from, const std::string &to) {
        size_t pos = 0;
        while ((pos = out.find(from, pos)) != std::string::npos) {
            out.replace(pos, from.size(), to);
            pos += to.size();
        }
    };
    replaceAll("&amp;", "&");
    replaceAll("&lt;", "<");
    replaceAll("&gt;", ">");
    replaceAll("&quot;", "\"");
    replaceAll("\\n", "\n");
    return trim(out);
}

static std::string toLower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Split top-level comma-separated args, respecting quotes and nested parens/braces
static std::vector<std::string> splitArgs(const std::string &s) {
    std::vector<std::string> out;
    std::string cur;
    bool inQuote = false;
    int depthParen = 0;
    int depthBrace = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c == '"' && (i == 0 || s[i - 1] != '\\')) {
            inQuote = !inQuote;
            cur.push_back(c);
        } else if (!inQuote && c == '(') {
            ++depthParen;
            cur.push_back(c);
        } else if (!inQuote && c == ')' && depthParen > 0) {
            --depthParen;
            cur.push_back(c);
        } else if (!inQuote && c == '{') {
            ++depthBrace;
            cur.push_back(c);
        } else if (!inQuote && c == '}' && depthBrace > 0) {
            --depthBrace;
            cur.push_back(c);
        } else if (!inQuote && depthParen == 0 && depthBrace == 0 && c == ',') {
            out.push_back(trim(cur));
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty() || !out.empty()) {
        out.push_back(trim(cur));
    }
    return out;
}

static std::string unquote(const std::string &s) {
    std::string t = trim(s);
    if (t.size() >= 2 && ((t.front() == '"' && t.back() == '"') ||
                          (t.front() == '{' && t.back() == '}'))) {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

static double parseDoubleSafe(const std::string &s, double fallback = 0.0) {
    std::string t = trim(s);
    if (t.empty()) return fallback;
    char *end = nullptr;
    double v = std::strtod(t.c_str(), &end);
    if (end == t.c_str() || !std::isfinite(v)) return fallback;
    return v;
}

static bool parseParamDecl(const std::string &decl, FilterParam &out) {
    size_t eq = decl.find('=');
    if (eq == std::string::npos) return false;
    out.label = stripHtmlTags(trim(decl.substr(0, eq)));
    std::string rhs = trim(decl.substr(eq + 1));

    // Strip leading visibility/update prefixes (~, _, ~)
    while (!rhs.empty() && (rhs[0] == '~' || rhs[0] == '_')) {
        rhs.erase(rhs.begin());
    }

    size_t openIdx = rhs.find_first_of("({");
    if (openIdx == std::string::npos) return false;
    char openCh = rhs[openIdx];
    char closeCh = (openCh == '(') ? ')' : '}';
    size_t closeIdx = rhs.rfind(closeCh);
    if (closeIdx == std::string::npos || closeIdx <= openIdx) return false;

    std::string typeName = toLower(trim(rhs.substr(0, openIdx)));
    std::string inner = rhs.substr(openIdx + 1, closeIdx - openIdx - 1);
    auto args = splitArgs(inner);

    if (typeName == "float") {
        out.kind = ParamKind::Float;
        out.defVal = args.size() > 0 ? parseDoubleSafe(args[0], 0.0) : 0.0;
        out.minVal = args.size() > 1 ? parseDoubleSafe(args[1], 0.0) : 0.0;
        out.maxVal = args.size() > 2 ? parseDoubleSafe(args[2], 100.0) : 100.0;
        if (out.maxVal <= out.minVal) out.maxVal = out.minVal + 1.0;
        out.resetToDefault();
        return true;
    }
    if (typeName == "int") {
        out.kind = ParamKind::Int;
        out.defVal = std::round(args.size() > 0 ? parseDoubleSafe(args[0], 0.0) : 0.0);
        out.minVal = std::round(args.size() > 1 ? parseDoubleSafe(args[1], 0.0) : 0.0);
        out.maxVal = std::round(args.size() > 2 ? parseDoubleSafe(args[2], 100.0) : 100.0);
        if (out.maxVal <= out.minVal) out.maxVal = out.minVal + 1.0;
        out.resetToDefault();
        return true;
    }
    if (typeName == "bool") {
        out.kind = ParamKind::Bool;
        out.boolVal = !args.empty() && parseDoubleSafe(args[0], 0.0) != 0.0;
        out.resetToDefault();
        return true;
    }
    if (typeName == "choice") {
        out.kind = ParamKind::Choice;
        size_t startIdx = 0;
        if (!args.empty() && !args[0].empty() && args[0][0] != '"') {
            out.choiceIdx = static_cast<int>(std::round(parseDoubleSafe(args[0], 0.0)));
            startIdx = 1;
        } else {
            out.choiceIdx = 0;
        }
        for (size_t i = startIdx; i < args.size(); ++i) {
            std::string item = unquote(args[i]);
            if (!item.empty()) out.choices.push_back(item);
        }
        if (out.choices.empty()) out.choices.push_back("Default");
        out.choiceIdx = std::clamp(out.choiceIdx, 0, static_cast<int>(out.choices.size()) - 1);
        out.resetToDefault();
        return true;
    }
    if (typeName == "color") {
        out.kind = ParamKind::Color;
        out.colorRgba[0] = std::clamp(static_cast<int>(std::round(args.size() > 0 ? parseDoubleSafe(args[0], 255) : 255)), 0, 255);
        out.colorRgba[1] = std::clamp(static_cast<int>(std::round(args.size() > 1 ? parseDoubleSafe(args[1], 255) : 255)), 0, 255);
        out.colorRgba[2] = std::clamp(static_cast<int>(std::round(args.size() > 2 ? parseDoubleSafe(args[2], 255) : 255)), 0, 255);
        if (args.size() >= 4) {
            out.hasAlpha = true;
            out.colorRgba[3] = std::clamp(static_cast<int>(std::round(parseDoubleSafe(args[3], 255))), 0, 255);
        } else {
            out.hasAlpha = false;
            out.colorRgba[3] = 255;
        }
        out.resetToDefault();
        return true;
    }
    if (typeName == "text" || typeName == "file" || typeName == "folder") {
        out.kind = ParamKind::Text;
        if (typeName == "text" && args.size() >= 2 && !args[0].empty() &&
            std::isdigit(static_cast<unsigned char>(args[0][0]))) {
            out.textVal = unquote(args[1]);
        } else if (!args.empty()) {
            out.textVal = unquote(args[0]);
        }
        out.resetToDefault();
        return true;
    }
    if (typeName == "button") {
        out.kind = ParamKind::Value;
        out.rawValue = "0";
        out.resetToDefault();
        return true;
    }
    if (typeName == "value" || typeName == "const") {
        out.kind = ParamKind::Value;
        out.rawValue = trim(inner);
        out.resetToDefault();
        return true;
    }
    if (typeName == "point") {
        out.kind = ParamKind::Value;
        double px = args.size() > 0 ? parseDoubleSafe(args[0], 50.0) : 50.0;
        double py = args.size() > 1 ? parseDoubleSafe(args[1], 50.0) : 50.0;
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.2f,%.2f", px, py);
        out.rawValue = buf;
        out.resetToDefault();
        return true;
    }
    if (typeName == "separator") {
        out.kind = ParamKind::Separator;
        return true;
    }
    if (typeName == "note") {
        std::string txt = stripHtmlTags(unquote(inner));
        if (txt.empty() || txt.find("Author:") != std::string::npos) return false;
        out.kind = ParamKind::Note;
        out.textVal = txt;
        return true;
    }
    return false;
}

static std::vector<GmicFilter> parseGmicGuiFilters() {
    std::vector<GmicFilter> filters;
    const gmic_image<char> &stdlibImg = gmic::decompress_stdlib();
    if (!stdlibImg._data || stdlibImg._width == 0 || stdlibImg._height == 0) {
        return filters;
    }
    const size_t totalLen = static_cast<size_t>(stdlibImg._width) * static_cast<size_t>(stdlibImg._height);
    std::string text(stdlibImg._data, totalLen);

    // Pre-join lines with trailing backslash continuations
    std::vector<std::string> lines;
    std::istringstream iss(text);
    std::string rawLine;
    std::string accum;
    bool continuing = false;
    while (std::getline(iss, rawLine)) {
        if (!rawLine.empty() && rawLine.back() == '\r') rawLine.pop_back();
        if (continuing) {
            std::string part = rawLine;
            if (part.rfind("#@gui :", 0) == 0) part = part.substr(7);
            else if (part.rfind("#@gui", 0) == 0) part = part.substr(5);
            else if (!part.empty() && part[0] == '#') part = part.substr(1);
            accum += trim(part);
        } else {
            if (rawLine.rfind("#@gui", 0) != 0) continue;
            accum = rawLine;
        }
        if (!accum.empty() && accum.back() == '\\') {
            accum.pop_back();
            continuing = true;
        } else {
            lines.push_back(std::move(accum));
            accum.clear();
            continuing = false;
        }
    }
    if (!accum.empty()) lines.push_back(std::move(accum));

    std::string curCategory = "General";
    GmicFilter *activeFilter = nullptr;

    for (const std::string &line : lines) {
        if (line.rfind("#@gui :", 0) == 0) {
            if (!activeFilter) continue;
            std::string body = trim(line.substr(7));
            auto parts = splitArgs(body);
            for (const std::string &part : parts) {
                FilterParam p;
                if (parseParamDecl(part, p)) {
                    activeFilter->params.push_back(std::move(p));
                }
            }
            continue;
        }

        if (line.rfind("#@gui ", 0) == 0) {
            std::string rest = trim(line.substr(6));
            if (rest.empty()) continue;

            // Category header: #@gui ____<b>Artistic</b>  or #@gui _
            if (rest[0] == '_') {
                activeFilter = nullptr;
                std::string stripped = rest;
                while (!stripped.empty() && stripped[0] == '_') stripped.erase(stripped.begin());
                stripped = stripHtmlTags(stripped);
                if (!stripped.empty()) {
                    curCategory = stripped;
                }
                continue;
            }

            size_t colon = rest.find(':');
            if (colon == std::string::npos) continue;

            std::string filterName = stripHtmlTags(trim(rest.substr(0, colon)));
            std::string cmdPart = trim(rest.substr(colon + 1));
            auto cmdParts = splitArgs(cmdPart);
            if (cmdParts.empty()) continue;

            std::string cmd = trim(cmdParts[0]);
            std::string prevCmd = cmdParts.size() > 1 ? trim(cmdParts[1]) : cmd;
            // Strip preview mode suffix like "(0)" or "(1)"
            size_t paren = prevCmd.find('(');
            if (paren != std::string::npos) {
                prevCmd = trim(prevCmd.substr(0, paren));
            }
            if (prevCmd.empty() || prevCmd == "_none_") prevCmd = cmd;

            // Skip non-filter meta entries
            if (cmd.empty() || cmd == "_none_" ||
                curCategory == "About" ||
                cmd.rfind("gui_", 0) == 0 ||
                cmd.rfind("fx_animate_", 0) == 0) {
                activeFilter = nullptr;
                continue;
            }

            GmicFilter f;
            f.category = curCategory;
            f.name = filterName;
            f.command = cmd;
            f.previewCommand = prevCmd;
            filters.push_back(std::move(f));
            activeFilter = &filters.back();
        }
    }

    return filters;
}

static std::string buildFilterCommand(const GmicFilter &f, bool forPreview) {
    std::string cmd = forPreview && !f.previewCommand.empty() ? f.previewCommand : f.command;
    std::vector<std::string> args;
    for (const auto &p : f.params) {
        char buf[128];
        switch (p.kind) {
            case ParamKind::Float:
                std::snprintf(buf, sizeof(buf), "%.4g", p.curNum);
                args.emplace_back(buf);
                break;
            case ParamKind::Int:
                std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(std::round(p.curNum)));
                args.emplace_back(buf);
                break;
            case ParamKind::Bool:
                args.emplace_back(p.curBool ? "1" : "0");
                break;
            case ParamKind::Choice:
                std::snprintf(buf, sizeof(buf), "%d", p.curChoice);
                args.emplace_back(buf);
                break;
            case ParamKind::Color:
                if (p.hasAlpha) {
                    std::snprintf(buf, sizeof(buf), "%d,%d,%d,%d",
                                  p.curRgba[0], p.curRgba[1], p.curRgba[2], p.curRgba[3]);
                } else {
                    std::snprintf(buf, sizeof(buf), "%d,%d,%d",
                                  p.curRgba[0], p.curRgba[1], p.curRgba[2]);
                }
                args.emplace_back(buf);
                break;
            case ParamKind::Text: {
                std::string esc = p.curText;
                std::replace(esc.begin(), esc.end(), '"', '\'');
                args.emplace_back("\"" + esc + "\"");
                break;
            }
            case ParamKind::Value:
                args.push_back(p.rawValue);
                break;
            case ParamKind::Note:
            case ParamKind::Separator:
                break;
        }
    }
    if (!args.empty()) {
        cmd.push_back(' ');
        for (size_t i = 0; i < args.size(); ++i) {
            if (i > 0) cmd.push_back(',');
            cmd += args[i];
        }
    }
    return cmd;
}

// Convert interleaved float RGBA/RGB [0..1] -> planar G'MIC image [0..255]
static void floatInterleavedToGmic(const std::vector<float> &src,
                                   int w, int h, int channels,
                                   gmic_image<float> &dst) {
    dst.assign(static_cast<unsigned int>(w), static_cast<unsigned int>(h), 1,
               static_cast<unsigned int>(channels));
    const size_t plane = static_cast<size_t>(w) * static_cast<size_t>(h);
    for (size_t i = 0; i < plane; ++i) {
        for (int c = 0; c < channels; ++c) {
            dst._data[static_cast<size_t>(c) * plane + i] = src[i * channels + c] * 255.0f;
        }
    }
}

// Convert planar G'MIC image [0..255] -> interleaved float RGBA/RGB [0..1] (sized to dstW x dstH)
static void gmicToFloatInterleaved(const gmic_image<float> &src,
                                   int dstW, int dstH, int dstChannels,
                                   std::vector<float> &dst) {
    dst.assign(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * static_cast<size_t>(dstChannels), 1.0f);
    if (!src._data || src._width == 0 || src._height == 0 || src._spectrum == 0) return;

    const int sw = static_cast<int>(src._width);
    const int sh = static_cast<int>(src._height);
    const int sc = static_cast<int>(src._spectrum);
    const size_t sPlane = static_cast<size_t>(sw) * static_cast<size_t>(sh);

    for (int y = 0; y < dstH; ++y) {
        const int sy = (sh == dstH) ? y : std::min(sh - 1, (y * sh) / dstH);
        for (int x = 0; x < dstW; ++x) {
            const int sx = (sw == dstW) ? x : std::min(sw - 1, (x * sw) / dstW);
            const size_t sIdx = static_cast<size_t>(sy) * sw + sx;
            const size_t dIdx = (static_cast<size_t>(y) * dstW + x) * dstChannels;

            float r = src._data[sIdx] / 255.0f;
            float g = (sc >= 3 ? src._data[sPlane + sIdx] : src._data[sIdx]) / 255.0f;
            float b = (sc >= 3 ? src._data[2 * sPlane + sIdx] : src._data[sIdx]) / 255.0f;
            float a = 1.0f;
            if (sc == 2) a = src._data[sPlane + sIdx] / 255.0f;
            else if (sc >= 4) a = src._data[3 * sPlane + sIdx] / 255.0f;

            r = std::clamp(std::isfinite(r) ? r : 0.0f, 0.0f, 1.0f);
            g = std::clamp(std::isfinite(g) ? g : 0.0f, 0.0f, 1.0f);
            b = std::clamp(std::isfinite(b) ? b : 0.0f, 0.0f, 1.0f);
            a = std::clamp(std::isfinite(a) ? a : 1.0f, 0.0f, 1.0f);

            if (dstChannels == 1) {
                dst[dIdx] = r;
            } else if (dstChannels == 2) {
                dst[dIdx] = r;
                dst[dIdx + 1] = a;
            } else if (dstChannels == 3) {
                dst[dIdx] = r;
                dst[dIdx + 1] = g;
                dst[dIdx + 2] = b;
            } else {
                dst[dIdx] = r;
                dst[dIdx + 1] = g;
                dst[dIdx + 2] = b;
                dst[dIdx + 3] = a;
            }
        }
    }
}

struct GmicDialogState {
    GimpImage *image = nullptr;
    GimpDrawable *drawable = nullptr;
    int fullW = 0;
    int fullH = 0;
    int fullChannels = 4;
    bool hasAlpha = true;

    int prevW = 0;
    int prevH = 0;
    std::vector<float> origPreviewRgba;

    std::vector<GmicFilter> filters;
    int selectedFilterIdx = -1;
    bool splitPreview = true;
    bool updatingWidgets = false;
    bool dirtySinceApply = true;
    guint previewTimerId = 0;

    std::unique_ptr<gmic> gmicEngine;

    GtkWidget *dialog = nullptr;
    GtkWidget *searchEntry = nullptr;
    GtkWidget *treeView = nullptr;
    GtkTreeStore *treeStore = nullptr;
    GtkWidget *previewImage = nullptr;
    GtkWidget *statusLabel = nullptr;
    GtkWidget *paramsBox = nullptr;
    GtkWidget *filterTitleLabel = nullptr;
    GtkWidget *cmdEntry = nullptr;
    GtkWidget *splitCheck = nullptr;
};

static bool runGmicOnRgba(GmicDialogState *st,
                          const std::string &command,
                          const std::vector<float> &srcRgba,
                          int w, int h, int channels,
                          std::vector<float> &dstRgba,
                          std::string &errorOut) {
    if (command.empty()) {
        dstRgba = srcRgba;
        return true;
    }
    try {
        gmic_list<float> imgs;
        imgs.assign(1);
        floatInterleavedToGmic(srcRgba, w, h, channels, imgs(0));

        gmic_list<char> names;
        names.assign(1);
        const char *layerName = "GIMP Layer";
        const unsigned int nameLen = static_cast<unsigned int>(std::strlen(layerName) + 1);
        names(0).assign(nameLen, 1, 1, 1);
        std::memcpy(names(0)._data, layerName, nameLen);

        if (!st->gmicEngine) {
            gmic::init_rc();
            st->gmicEngine = std::make_unique<gmic>();
        }
        std::string fullCmd = "v - " + command;
        st->gmicEngine->run(fullCmd.c_str(), imgs, names);

        if (imgs._width == 0) {
            errorOut = "Filter produced no output image.";
            return false;
        }
        gmicToFloatInterleaved(imgs(0), w, h, channels, dstRgba);
        return true;
    } catch (const gmic_exception &e) {
        errorOut = e.what();
        return false;
    } catch (const std::exception &e) {
        errorOut = e.what();
        return false;
    } catch (...) {
        errorOut = "Unknown G'MIC execution error";
        return false;
    }
}

static void renderPreviewPixbuf(GmicDialogState *st, const std::vector<float> &filteredRgba) {
    GdkPixbuf *pb = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, st->prevW, st->prevH);
    guchar *pixels = gdk_pixbuf_get_pixels(pb);
    const int rowstride = gdk_pixbuf_get_rowstride(pb);
    const int splitX = st->splitPreview ? (st->prevW / 2) : -1;

    for (int y = 0; y < st->prevH; ++y) {
        guchar *row = pixels + y * rowstride;
        for (int x = 0; x < st->prevW; ++x) {
            const size_t idx = (static_cast<size_t>(y) * st->prevW + x) * 4u;
            const bool useOrig = (splitX >= 0 && x < splitX);
            const auto &src = useOrig ? st->origPreviewRgba : filteredRgba;
            if (splitX >= 0 && x == splitX) {
                row[x * 4 + 0] = 240;
                row[x * 4 + 1] = 240;
                row[x * 4 + 2] = 240;
                row[x * 4 + 3] = 255;
            } else {
                row[x * 4 + 0] = static_cast<guchar>(std::clamp(src[idx + 0], 0.0f, 1.0f) * 255.0f);
                row[x * 4 + 1] = static_cast<guchar>(std::clamp(src[idx + 1], 0.0f, 1.0f) * 255.0f);
                row[x * 4 + 2] = static_cast<guchar>(std::clamp(src[idx + 2], 0.0f, 1.0f) * 255.0f);
                row[x * 4 + 3] = static_cast<guchar>(std::clamp(src[idx + 3], 0.0f, 1.0f) * 255.0f);
            }
        }
    }
    gtk_image_set_from_pixbuf(GTK_IMAGE(st->previewImage), pb);
    g_object_unref(pb);
}

static gboolean doPreviewUpdate(gpointer userData) {
    auto *st = static_cast<GmicDialogState *>(userData);
    st->previewTimerId = 0;

    std::string cmd = trim(gtk_entry_get_text(GTK_ENTRY(st->cmdEntry)));
    if (cmd.empty()) {
        renderPreviewPixbuf(st, st->origPreviewRgba);
        gtk_label_set_text(GTK_LABEL(st->statusLabel), "Select a G'MIC filter or enter a command.");
        return G_SOURCE_REMOVE;
    }

    gtk_label_set_text(GTK_LABEL(st->statusLabel), "Rendering preview...");
    while (gtk_events_pending()) gtk_main_iteration();

    std::vector<float> filtered;
    std::string err;
    if (runGmicOnRgba(st, cmd, st->origPreviewRgba, st->prevW, st->prevH, 4, filtered, err)) {
        renderPreviewPixbuf(st, filtered);
        gtk_label_set_text(GTK_LABEL(st->statusLabel),
                           st->splitPreview ? "Preview updated (Left: Original | Right: Filtered)" : "Preview updated");
    } else {
        renderPreviewPixbuf(st, st->origPreviewRgba);
        std::string msg = "Preview note: " + err.substr(0, 120);
        gtk_label_set_text(GTK_LABEL(st->statusLabel), msg.c_str());
    }
    return G_SOURCE_REMOVE;
}

static void schedulePreviewUpdate(GmicDialogState *st, guint delayMs = 200) {
    if (st->previewTimerId != 0) {
        g_source_remove(st->previewTimerId);
    }
    st->previewTimerId = g_timeout_add(delayMs, doPreviewUpdate, st);
}

static void syncCommandFromFilter(GmicDialogState *st) {
    if (st->selectedFilterIdx < 0 || st->selectedFilterIdx >= static_cast<int>(st->filters.size())) return;
    std::string cmd = buildFilterCommand(st->filters[st->selectedFilterIdx], false);
    st->updatingWidgets = true;
    gtk_entry_set_text(GTK_ENTRY(st->cmdEntry), cmd.c_str());
    st->updatingWidgets = false;
    st->dirtySinceApply = true;
    schedulePreviewUpdate(st, 180);
}

static void rebuildParamsPanel(GmicDialogState *st) {
    GList *children = gtk_container_get_children(GTK_CONTAINER(st->paramsBox));
    for (GList *it = children; it != nullptr; it = it->next) {
        gtk_widget_destroy(GTK_WIDGET(it->data));
    }
    g_list_free(children);

    if (st->selectedFilterIdx < 0 || st->selectedFilterIdx >= static_cast<int>(st->filters.size())) {
        gtk_label_set_text(GTK_LABEL(st->filterTitleLabel), "Custom G'MIC Command");
        return;
    }

    GmicFilter &f = st->filters[st->selectedFilterIdx];
    std::string title = f.category + " / " + f.name;
    gtk_label_set_text(GTK_LABEL(st->filterTitleLabel), title.c_str());

    for (size_t i = 0; i < f.params.size(); ++i) {
        FilterParam &p = f.params[i];
        switch (p.kind) {
            case ParamKind::Float:
            case ParamKind::Int: {
                GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
                GtkWidget *lbl = gtk_label_new(p.label.c_str());
                gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
                gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
                gtk_box_pack_start(GTK_BOX(vbox), lbl, FALSE, FALSE, 0);

                double step = (p.kind == ParamKind::Int) ? 1.0 : std::max(0.01, (p.maxVal - p.minVal) / 100.0);
                GtkWidget *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, p.minVal, p.maxVal, step);
                gtk_scale_set_digits(GTK_SCALE(scale), p.kind == ParamKind::Int ? 0 : 2);
                gtk_scale_set_value_pos(GTK_SCALE(scale), GTK_POS_RIGHT);
                gtk_range_set_value(GTK_RANGE(scale), p.curNum);
                g_object_set_data(G_OBJECT(scale), "param-idx", GINT_TO_POINTER(static_cast<int>(i)));
                g_signal_connect(scale, "value-changed", G_CALLBACK(+[](GtkRange *r, gpointer data) {
                    auto *s = static_cast<GmicDialogState *>(data);
                    if (s->updatingWidgets || s->selectedFilterIdx < 0) return;
                    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(r), "param-idx"));
                    auto &param = s->filters[s->selectedFilterIdx].params[idx];
                    param.curNum = gtk_range_get_value(r);
                    syncCommandFromFilter(s);
                }), st);
                gtk_box_pack_start(GTK_BOX(vbox), scale, FALSE, FALSE, 0);
                gtk_box_pack_start(GTK_BOX(st->paramsBox), vbox, FALSE, FALSE, 2);
                break;
            }
            case ParamKind::Bool: {
                GtkWidget *chk = gtk_check_button_new_with_label(p.label.c_str());
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(chk), p.curBool);
                g_object_set_data(G_OBJECT(chk), "param-idx", GINT_TO_POINTER(static_cast<int>(i)));
                g_signal_connect(chk, "toggled", G_CALLBACK(+[](GtkToggleButton *tb, gpointer data) {
                    auto *s = static_cast<GmicDialogState *>(data);
                    if (s->updatingWidgets || s->selectedFilterIdx < 0) return;
                    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(tb), "param-idx"));
                    s->filters[s->selectedFilterIdx].params[idx].curBool = gtk_toggle_button_get_active(tb);
                    syncCommandFromFilter(s);
                }), st);
                gtk_box_pack_start(GTK_BOX(st->paramsBox), chk, FALSE, FALSE, 2);
                break;
            }
            case ParamKind::Choice: {
                GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
                GtkWidget *lbl = gtk_label_new(p.label.c_str());
                gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
                gtk_box_pack_start(GTK_BOX(vbox), lbl, FALSE, FALSE, 0);

                GtkWidget *combo = gtk_combo_box_text_new();
                for (const auto &opt : p.choices) {
                    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), opt.c_str());
                }
                gtk_combo_box_set_active(GTK_COMBO_BOX(combo), p.curChoice);
                g_object_set_data(G_OBJECT(combo), "param-idx", GINT_TO_POINTER(static_cast<int>(i)));
                g_signal_connect(combo, "changed", G_CALLBACK(+[](GtkComboBox *cb, gpointer data) {
                    auto *s = static_cast<GmicDialogState *>(data);
                    if (s->updatingWidgets || s->selectedFilterIdx < 0) return;
                    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(cb), "param-idx"));
                    int act = gtk_combo_box_get_active(cb);
                    if (act >= 0) {
                        s->filters[s->selectedFilterIdx].params[idx].curChoice = act;
                        syncCommandFromFilter(s);
                    }
                }), st);
                gtk_box_pack_start(GTK_BOX(vbox), combo, FALSE, FALSE, 0);
                gtk_box_pack_start(GTK_BOX(st->paramsBox), vbox, FALSE, FALSE, 2);
                break;
            }
            case ParamKind::Color: {
                GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
                GtkWidget *lbl = gtk_label_new(p.label.c_str());
                gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
                gtk_box_pack_start(GTK_BOX(hbox), lbl, TRUE, TRUE, 0);

                GdkRGBA rgba = {
                    p.curRgba[0] / 255.0,
                    p.curRgba[1] / 255.0,
                    p.curRgba[2] / 255.0,
                    p.curRgba[3] / 255.0
                };
                GtkWidget *btn = gtk_color_button_new_with_rgba(&rgba);
                gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(btn), p.hasAlpha);
                g_object_set_data(G_OBJECT(btn), "param-idx", GINT_TO_POINTER(static_cast<int>(i)));
                g_signal_connect(btn, "color-set", G_CALLBACK(+[](GtkColorButton *cb, gpointer data) {
                    auto *s = static_cast<GmicDialogState *>(data);
                    if (s->updatingWidgets || s->selectedFilterIdx < 0) return;
                    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(cb), "param-idx"));
                    GdkRGBA c{};
                    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(cb), &c);
                    auto &param = s->filters[s->selectedFilterIdx].params[idx];
                    param.curRgba[0] = std::clamp(static_cast<int>(std::round(c.red * 255.0)), 0, 255);
                    param.curRgba[1] = std::clamp(static_cast<int>(std::round(c.green * 255.0)), 0, 255);
                    param.curRgba[2] = std::clamp(static_cast<int>(std::round(c.blue * 255.0)), 0, 255);
                    param.curRgba[3] = std::clamp(static_cast<int>(std::round(c.alpha * 255.0)), 0, 255);
                    syncCommandFromFilter(s);
                }), st);
                gtk_box_pack_end(GTK_BOX(hbox), btn, FALSE, FALSE, 0);
                gtk_box_pack_start(GTK_BOX(st->paramsBox), hbox, FALSE, FALSE, 2);
                break;
            }
            case ParamKind::Text: {
                GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
                GtkWidget *lbl = gtk_label_new(p.label.c_str());
                gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
                gtk_box_pack_start(GTK_BOX(vbox), lbl, FALSE, FALSE, 0);

                GtkWidget *entry = gtk_entry_new();
                gtk_entry_set_text(GTK_ENTRY(entry), p.curText.c_str());
                g_object_set_data(G_OBJECT(entry), "param-idx", GINT_TO_POINTER(static_cast<int>(i)));
                g_signal_connect(entry, "changed", G_CALLBACK(+[](GtkEditable *ed, gpointer data) {
                    auto *s = static_cast<GmicDialogState *>(data);
                    if (s->updatingWidgets || s->selectedFilterIdx < 0) return;
                    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(ed), "param-idx"));
                    s->filters[s->selectedFilterIdx].params[idx].curText = gtk_entry_get_text(GTK_ENTRY(ed));
                    syncCommandFromFilter(s);
                }), st);
                gtk_box_pack_start(GTK_BOX(vbox), entry, FALSE, FALSE, 0);
                gtk_box_pack_start(GTK_BOX(st->paramsBox), vbox, FALSE, FALSE, 2);
                break;
            }
            case ParamKind::Note: {
                GtkWidget *lbl = gtk_label_new(p.textVal.c_str());
                gtk_label_set_line_wrap(GTK_LABEL(lbl), TRUE);
                gtk_label_set_max_width_chars(GTK_LABEL(lbl), 32);
                gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
                gtk_box_pack_start(GTK_BOX(st->paramsBox), lbl, FALSE, FALSE, 2);
                break;
            }
            case ParamKind::Separator: {
                GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
                gtk_box_pack_start(GTK_BOX(st->paramsBox), sep, FALSE, FALSE, 4);
                break;
            }
            case ParamKind::Value:
                break;
        }
    }

    GtkWidget *resetBtn = gtk_button_new_with_label("Reset Defaults");
    g_signal_connect(resetBtn, "clicked", G_CALLBACK(+[](GtkButton *, gpointer data) {
        auto *s = static_cast<GmicDialogState *>(data);
        if (s->selectedFilterIdx < 0) return;
        for (auto &param : s->filters[s->selectedFilterIdx].params) {
            param.resetToDefault();
        }
        rebuildParamsPanel(s);
        syncCommandFromFilter(s);
    }), st);
    gtk_box_pack_start(GTK_BOX(st->paramsBox), resetBtn, FALSE, FALSE, 6);

    gtk_widget_show_all(st->paramsBox);
}

static void populateFilterTree(GmicDialogState *st, const std::string &query) {
    gtk_tree_store_clear(st->treeStore);
    std::string q = toLower(trim(query));

    // Group matching filters by category preserving order
    std::vector<std::string> catOrder;
    std::vector<std::vector<int>> catItems;
    for (size_t i = 0; i < st->filters.size(); ++i) {
        const auto &f = st->filters[i];
        if (!q.empty()) {
            if (toLower(f.name).find(q) == std::string::npos &&
                toLower(f.category).find(q) == std::string::npos &&
                toLower(f.command).find(q) == std::string::npos) {
                continue;
            }
        }
        auto it = std::find(catOrder.begin(), catOrder.end(), f.category);
        size_t idx = 0;
        if (it == catOrder.end()) {
            idx = catOrder.size();
            catOrder.push_back(f.category);
            catItems.emplace_back();
        } else {
            idx = static_cast<size_t>(std::distance(catOrder.begin(), it));
        }
        catItems[idx].push_back(static_cast<int>(i));
    }

    for (size_t c = 0; c < catOrder.size(); ++c) {
        GtkTreeIter catIter;
        gtk_tree_store_append(st->treeStore, &catIter, nullptr);
        std::string catLabel = catOrder[c] + " (" + std::to_string(catItems[c].size()) + ")";
        gtk_tree_store_set(st->treeStore, &catIter, 0, catLabel.c_str(), 1, -1, -1);

        for (int filterIdx : catItems[c]) {
            GtkTreeIter itemIter;
            gtk_tree_store_append(st->treeStore, &itemIter, &catIter);
            gtk_tree_store_set(st->treeStore, &itemIter,
                               0, st->filters[filterIdx].name.c_str(),
                               1, filterIdx, -1);
        }
    }

    if (!q.empty()) {
        gtk_tree_view_expand_all(GTK_TREE_VIEW(st->treeView));
    }
}

static bool applyCurrentCommandToDrawable(GmicDialogState *st) {
    std::string cmd = trim(gtk_entry_get_text(GTK_ENTRY(st->cmdEntry)));
    if (cmd.empty()) return false;

    gimp_progress_init("Applying G'MIC filter...");
    gimp_progress_pulse();
    gtk_label_set_text(GTK_LABEL(st->statusLabel), "Applying G'MIC filter to layer...");
    while (gtk_events_pending()) gtk_main_iteration();

    GeglBuffer *srcBuf = gimp_drawable_get_buffer(st->drawable);
    GeglBuffer *dstBuf = gimp_drawable_get_shadow_buffer(st->drawable);
    const Babl *fmt = st->hasAlpha ? babl_format("R'G'B'A float") : babl_format("R'G'B' float");
    const int ch = st->hasAlpha ? 4 : 3;

    GeglRectangle rect = {0, 0, st->fullW, st->fullH};
    std::vector<float> srcPixels(static_cast<size_t>(st->fullW) * st->fullH * ch);
    gegl_buffer_get(srcBuf, &rect, 1.0, fmt, srcPixels.data(), GEGL_AUTO_ROWSTRIDE, GEGL_ABYSS_NONE);

    std::vector<float> dstPixels;
    std::string err;
    bool ok = runGmicOnRgba(st, cmd, srcPixels, st->fullW, st->fullH, ch, dstPixels, err);
    if (ok) {
        gimp_image_undo_group_start(st->image);
        gegl_buffer_set(dstBuf, &rect, 0, fmt, dstPixels.data(), GEGL_AUTO_ROWSTRIDE);
        gegl_buffer_flush(dstBuf);
        gimp_drawable_merge_shadow(st->drawable, TRUE);
        gimp_drawable_update(st->drawable, 0, 0, st->fullW, st->fullH);
        gimp_image_undo_group_end(st->image);
        gimp_displays_flush();
        st->dirtySinceApply = false;
        gtk_label_set_text(GTK_LABEL(st->statusLabel), "Filter applied to layer.");
    } else {
        GtkWidget *errDlg = gtk_message_dialog_new(
            GTK_WINDOW(st->dialog), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK,
            "G'MIC Error:\n%s", err.c_str());
        gtk_dialog_run(GTK_DIALOG(errDlg));
        gtk_widget_destroy(errDlg);
    }

    g_object_unref(srcBuf);
    g_object_unref(dstBuf);
    gimp_progress_end();
    return ok;
}

static void extractPreviewFromDrawable(GmicDialogState *st) {
    GeglBuffer *srcBuf = gimp_drawable_get_buffer(st->drawable);
    st->fullW = gimp_drawable_get_width(st->drawable);
    st->fullH = gimp_drawable_get_height(st->drawable);
    st->hasAlpha = gimp_drawable_has_alpha(st->drawable);
    st->fullChannels = st->hasAlpha ? 4 : 3;

    double scale = 1.0;
    if (st->fullW > kPreviewMaxDim || st->fullH > kPreviewMaxDim) {
        scale = std::min(static_cast<double>(kPreviewMaxDim) / std::max(1, st->fullW),
                         static_cast<double>(kPreviewMaxDim) / std::max(1, st->fullH));
    }
    st->prevW = std::max(1, static_cast<int>(std::round(st->fullW * scale)));
    st->prevH = std::max(1, static_cast<int>(std::round(st->fullH * scale)));

    GeglRectangle prevRect = {0, 0, st->prevW, st->prevH};
    st->origPreviewRgba.resize(static_cast<size_t>(st->prevW) * st->prevH * 4u);
    gegl_buffer_get(srcBuf, &prevRect, scale, babl_format("R'G'B'A float"),
                    st->origPreviewRgba.data(), GEGL_AUTO_ROWSTRIDE, GEGL_ABYSS_CLAMP);
    g_object_unref(srcBuf);
}

static gboolean runGmicDialog(GimpImage *image, GimpDrawable *drawable) {
    gimp_ui_init("gmic-gtk");

    GmicDialogState st;
    st.image = image;
    st.drawable = drawable;
    st.filters = parseGmicGuiFilters();
    extractPreviewFromDrawable(&st);

    GtkWidget *dlg = gimp_dialog_new(
        "G'MIC-GTK (libgmic)", "gmic-gtk",
        nullptr, static_cast<GtkDialogFlags>(0),
        nullptr, nullptr,
        "_Cancel", GTK_RESPONSE_CANCEL,
        "_Apply", GTK_RESPONSE_APPLY,
        "_OK", GTK_RESPONSE_OK,
        nullptr);
    st.dialog = dlg;
    gtk_window_set_default_size(GTK_WINDOW(dlg), 880, 540);

    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(dlg));
    gtk_container_set_border_width(GTK_CONTAINER(content), 6);

    GtkWidget *mainHbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(content), mainHbox, TRUE, TRUE, 0);

    // 1. Left column: Search + Category/Filter Tree
    GtkWidget *leftVbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_size_request(leftVbox, 215, -1);
    st.searchEntry = gtk_search_entry_new();
    std::string placeholder = "Search " + std::to_string(st.filters.size()) + " G'MIC filters...";
    gtk_entry_set_placeholder_text(GTK_ENTRY(st.searchEntry), placeholder.c_str());
    g_signal_connect(st.searchEntry, "search-changed", G_CALLBACK(+[](GtkSearchEntry *se, gpointer data) {
        auto *s = static_cast<GmicDialogState *>(data);
        populateFilterTree(s, gtk_entry_get_text(GTK_ENTRY(se)));
    }), &st);
    gtk_box_pack_start(GTK_BOX(leftVbox), st.searchEntry, FALSE, FALSE, 0);

    st.treeStore = gtk_tree_store_new(2, G_TYPE_STRING, G_TYPE_INT);
    st.treeView = gtk_tree_view_new_with_model(GTK_TREE_MODEL(st.treeStore));
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(st.treeView), FALSE);
    GtkCellRenderer *renderer = gtk_cell_renderer_text_new();
    GtkTreeViewColumn *col = gtk_tree_view_column_new_with_attributes("Filter", renderer, "text", 0, nullptr);
    gtk_tree_view_append_column(GTK_TREE_VIEW(st.treeView), col);

    GtkTreeSelection *sel = gtk_tree_view_get_selection(GTK_TREE_VIEW(st.treeView));
    g_signal_connect(sel, "changed", G_CALLBACK(+[](GtkTreeSelection *selection, gpointer data) {
        auto *s = static_cast<GmicDialogState *>(data);
        GtkTreeModel *model = nullptr;
        GtkTreeIter iter;
        if (gtk_tree_selection_get_selected(selection, &model, &iter)) {
            int idx = -1;
            gtk_tree_model_get(model, &iter, 1, &idx, -1);
            if (idx >= 0 && idx < static_cast<int>(s->filters.size())) {
                s->selectedFilterIdx = idx;
                rebuildParamsPanel(s);
                syncCommandFromFilter(s);
            }
        }
    }), &st);

    GtkWidget *treeScroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(treeScroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(treeScroll), st.treeView);
    gtk_box_pack_start(GTK_BOX(leftVbox), treeScroll, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(mainHbox), leftVbox, FALSE, TRUE, 0);

    // 2. Center column: Live Split Preview
    GtkWidget *centerVbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *prevControls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    st.splitCheck = gtk_check_button_new_with_label("Split Preview");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(st.splitCheck), TRUE);
    g_signal_connect(st.splitCheck, "toggled", G_CALLBACK(+[](GtkToggleButton *tb, gpointer data) {
        auto *s = static_cast<GmicDialogState *>(data);
        s->splitPreview = gtk_toggle_button_get_active(tb);
        schedulePreviewUpdate(s, 50);
    }), &st);
    GtkWidget *refreshBtn = gtk_button_new_with_label("Refresh");
    g_signal_connect(refreshBtn, "clicked", G_CALLBACK(+[](GtkButton *, gpointer data) {
        schedulePreviewUpdate(static_cast<GmicDialogState *>(data), 10);
    }), &st);
    gtk_box_pack_start(GTK_BOX(prevControls), st.splitCheck, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(prevControls), refreshBtn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(centerVbox), prevControls, FALSE, FALSE, 0);

    GtkWidget *prevFrame = gtk_frame_new(nullptr);
    st.previewImage = gtk_image_new();
    gtk_container_add(GTK_CONTAINER(prevFrame), st.previewImage);
    gtk_box_pack_start(GTK_BOX(centerVbox), prevFrame, TRUE, TRUE, 0);

    st.statusLabel = gtk_label_new("Pick a filter from the list on the left.");
    gtk_label_set_ellipsize(GTK_LABEL(st.statusLabel), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(st.statusLabel), 0.0f);
    gtk_box_pack_start(GTK_BOX(centerVbox), st.statusLabel, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(mainHbox), centerVbox, TRUE, TRUE, 0);

    // 3. Right column: Dynamic Parameter Controls
    GtkWidget *rightVbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_size_request(rightVbox, 235, -1);
    st.filterTitleLabel = gtk_label_new("Parameters");
    gtk_label_set_xalign(GTK_LABEL(st.filterTitleLabel), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(st.filterTitleLabel), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(rightVbox), st.filterTitleLabel, FALSE, FALSE, 2);

    st.paramsBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_container_set_border_width(GTK_CONTAINER(st.paramsBox), 4);
    GtkWidget *paramsScroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(paramsScroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(paramsScroll), st.paramsBox);
    gtk_box_pack_start(GTK_BOX(rightVbox), paramsScroll, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(mainHbox), rightVbox, FALSE, TRUE, 0);

    // Bottom command bar (live G'MIC pipeline command, also editable directly)
    GtkWidget *cmdRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(cmdRow), gtk_label_new("G'MIC Command:"), FALSE, FALSE, 0);
    st.cmdEntry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(st.cmdEntry), "e.g. fx_rodilius 10,10,300,5,30,0,1,0");
    g_signal_connect(st.cmdEntry, "changed", G_CALLBACK(+[](GtkEditable *, gpointer data) {
        auto *s = static_cast<GmicDialogState *>(data);
        if (!s->updatingWidgets) {
            s->dirtySinceApply = true;
        }
    }), &st);
    g_signal_connect(st.cmdEntry, "activate", G_CALLBACK(+[](GtkEntry *, gpointer data) {
        schedulePreviewUpdate(static_cast<GmicDialogState *>(data), 10);
    }), &st);
    gtk_box_pack_start(GTK_BOX(cmdRow), st.cmdEntry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(content), cmdRow, FALSE, FALSE, 4);

    populateFilterTree(&st, "");
    renderPreviewPixbuf(&st, st.origPreviewRgba);
    gtk_widget_show_all(dlg);

    gboolean applied = FALSE;
    while (true) {
        gint resp = gtk_dialog_run(GTK_DIALOG(dlg));
        if (resp == GTK_RESPONSE_APPLY) {
            if (applyCurrentCommandToDrawable(&st)) {
                applied = TRUE;
                extractPreviewFromDrawable(&st);
                renderPreviewPixbuf(&st, st.origPreviewRgba);
            }
        } else if (resp == GTK_RESPONSE_OK) {
            if (st.dirtySinceApply || !applied) {
                if (applyCurrentCommandToDrawable(&st)) {
                    applied = TRUE;
                }
            }
            break;
        } else {
            break;
        }
    }

    if (st.previewTimerId != 0) {
        g_source_remove(st.previewTimerId);
    }
    gtk_widget_destroy(dlg);
    return applied;
}

} // namespace

// ---------------- GIMP 3 Plug-in Boilerplate ----------------

extern "C" {

typedef struct _GmicGtk      GmicGtk;
typedef struct _GmicGtkClass GmicGtkClass;

struct _GmicGtk {
    GimpPlugIn parent_instance;
};

struct _GmicGtkClass {
    GimpPlugInClass parent_class;
};

#define GMIC_GTK_TYPE (gmic_gtk_get_type())

GType gmic_gtk_get_type(void) G_GNUC_CONST;

static GList *gmic_gtk_query_procedures(GimpPlugIn *plug_in);
static GimpProcedure *gmic_gtk_create_procedure(GimpPlugIn *plug_in, const gchar *name);
static gboolean gmic_gtk_set_i18n(GimpPlugIn *plug_in, const gchar *proc_name,
                                  gchar **gettext_domain, gchar **catalog_dir);
static GimpValueArray *gmic_gtk_run(GimpProcedure *procedure,
                                    GimpRunMode run_mode,
                                    GimpImage *image,
                                    GimpDrawable **drawables,
                                    GimpProcedureConfig *config,
                                    gpointer run_data);

G_DEFINE_TYPE(GmicGtk, gmic_gtk, GIMP_TYPE_PLUG_IN)

GIMP_MAIN(GMIC_GTK_TYPE)

static void gmic_gtk_class_init(GmicGtkClass *klass) {
    GimpPlugInClass *plug_in_class = GIMP_PLUG_IN_CLASS(klass);
    plug_in_class->query_procedures = gmic_gtk_query_procedures;
    plug_in_class->create_procedure = gmic_gtk_create_procedure;
    plug_in_class->set_i18n = gmic_gtk_set_i18n;
}

static void gmic_gtk_init(GmicGtk *) {}

static gboolean gmic_gtk_set_i18n(GimpPlugIn *, const gchar *, gchar **, gchar **) {
    return FALSE;
}

static GList *gmic_gtk_query_procedures(GimpPlugIn *) {
    return g_list_append(nullptr, g_strdup(kPlugInProc));
}

static GimpProcedure *gmic_gtk_create_procedure(GimpPlugIn *plug_in, const gchar *name) {
    GimpProcedure *procedure = nullptr;
    if (std::strcmp(name, kPlugInProc) == 0) {
        procedure = gimp_image_procedure_new(plug_in, name, GIMP_PDB_PROC_TYPE_PLUGIN,
                                             gmic_gtk_run, nullptr, nullptr);
        gimp_procedure_set_image_types(procedure, "RGB*, GRAY*");
        gimp_procedure_set_sensitivity_mask(procedure, GIMP_PROCEDURE_SENSITIVE_DRAWABLE);
        gimp_procedure_set_menu_label(procedure, "_G'MIC...");
        gimp_procedure_add_menu_path(procedure, "<Image>/Filters");
        gimp_procedure_set_documentation(
            procedure,
            "Apply G'MIC (GREYC's Magic for Image Computing) filters",
            "Interactive GTK 3 interface to the native libgmic image processing library with 460+ built-in filters.",
            name);
        gimp_procedure_set_attribution(procedure, "GREYC / G'MIC Team & GIMP Android Port", "GPL-3.0 / CeCILL", "2027");
        gimp_procedure_add_string_argument(procedure, "command", "G'MIC command",
                                           "G'MIC command pipeline (for non-interactive mode)",
                                           "", G_PARAM_READWRITE);
    }
    return procedure;
}

static GimpValueArray *gmic_gtk_run(GimpProcedure *procedure,
                                    GimpRunMode run_mode,
                                    GimpImage *image,
                                    GimpDrawable **drawables,
                                    GimpProcedureConfig *config,
                                    gpointer) {
    gegl_init(nullptr, nullptr);

    if (!drawables || !drawables[0]) {
        return gimp_procedure_new_return_values(procedure, GIMP_PDB_CALLING_ERROR, nullptr);
    }
    GimpDrawable *drawable = drawables[0];

    if (run_mode == GIMP_RUN_INTERACTIVE) {
        runGmicDialog(image, drawable);
        return gimp_procedure_new_return_values(procedure, GIMP_PDB_SUCCESS, nullptr);
    }

    gchar *cmdStr = nullptr;
    g_object_get(config, "command", &cmdStr, nullptr);
    if (cmdStr && cmdStr[0]) {
        GmicDialogState st;
        st.image = image;
        st.drawable = drawable;
        st.fullW = gimp_drawable_get_width(drawable);
        st.fullH = gimp_drawable_get_height(drawable);
        st.hasAlpha = gimp_drawable_has_alpha(drawable);
        st.fullChannels = st.hasAlpha ? 4 : 3;

        GeglBuffer *srcBuf = gimp_drawable_get_buffer(drawable);
        GeglBuffer *dstBuf = gimp_drawable_get_shadow_buffer(drawable);
        const Babl *fmt = st.hasAlpha ? babl_format("R'G'B'A float") : babl_format("R'G'B' float");
        GeglRectangle rect = {0, 0, st.fullW, st.fullH};
        std::vector<float> srcPixels(static_cast<size_t>(st.fullW) * st.fullH * st.fullChannels);
        gegl_buffer_get(srcBuf, &rect, 1.0, fmt, srcPixels.data(), GEGL_AUTO_ROWSTRIDE, GEGL_ABYSS_NONE);

        std::vector<float> dstPixels;
        std::string err;
        bool ok = runGmicOnRgba(&st, cmdStr, srcPixels, st.fullW, st.fullH, st.fullChannels, dstPixels, err);
        if (ok) {
            gimp_image_undo_group_start(image);
            gegl_buffer_set(dstBuf, &rect, 0, fmt, dstPixels.data(), GEGL_AUTO_ROWSTRIDE);
            gegl_buffer_flush(dstBuf);
            gimp_drawable_merge_shadow(drawable, TRUE);
            gimp_drawable_update(drawable, 0, 0, st.fullW, st.fullH);
            gimp_image_undo_group_end(image);
            gimp_displays_flush();
        }
        g_object_unref(srcBuf);
        g_object_unref(dstBuf);
        g_free(cmdStr);
        return gimp_procedure_new_return_values(procedure, ok ? GIMP_PDB_SUCCESS : GIMP_PDB_EXECUTION_ERROR, nullptr);
    }
    g_free(cmdStr);
    return gimp_procedure_new_return_values(procedure, GIMP_PDB_SUCCESS, nullptr);
}

} // extern "C"
