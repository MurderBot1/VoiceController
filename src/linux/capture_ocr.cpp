// On-device OCR for Linux, which has none of its own: Tesseract (with Leptonica) and its English model are compiled
// into the app (cmake/modules/capture.cmake). Nothing is downloaded or written at run time.
#include <algorithm>
#include <memory>
#include <mutex>

#include <allheaders.h>  // Leptonica
#include <tesseract/baseapi.h>
#include <tesseract/resultiterator.h>

#include "linux/capture_linux.h"

// The model file, placed in the program's read-only data by the assembler.
__asm__(".pushsection .rodata\n"
        ".balign 16\n"
        "vc_eng_model_begin:\n"
        ".incbin \"" VC_ENG_TRAINEDDATA "\"\n"
        "vc_eng_model_end:\n"
        ".popsection\n");
extern "C" const char vc_eng_model_begin[] __attribute__((visibility("hidden")));
extern "C" const char vc_eng_model_end[] __attribute__((visibility("hidden")));

namespace vc::capture::posix {
namespace {

struct Engine {
    tesseract::TessBaseAPI api;
    bool ok = false;
    Engine() {
        setMsgSeverity(L_SEVERITY_NONE);  // Leptonica complains about image formats that are left out on purpose
        ok = api.Init(vc_eng_model_begin, (int)(vc_eng_model_end - vc_eng_model_begin), "eng", tesseract::OEM_LSTM_ONLY,
                      nullptr, 0, nullptr, nullptr, false, nullptr) == 0;
        if (ok) {
            api.SetPageSegMode(tesseract::PSM_SPARSE_TEXT);  // a screen is scattered labels, not pages
            api.SetVariable("debug_file", "/dev/null");
        }
    }
};

}  // namespace

bool ocr(const Image& img, std::vector<tools::screen::Line>& lines, std::string& error) {
    lines.clear();
    if (img.empty()) { error = "nothing was captured"; return false; }
    static std::mutex mu;  // one reading at a time: the engine is not reentrant and large
    std::lock_guard<std::mutex> lk(mu);
    static Engine engine;
    if (!engine.ok) { error = "the OCR engine could not be started"; return false; }

    // Small UI text is read much better enlarged.
    int w = img.width, h = img.height;
    Image big;
    const Image* src = &img;
    if (std::max(w, h) <= 5200 && (size_t)w * h <= 2600u * 1600u) {
        big = resize(img, w * 2, h * 2);
        src = &big;
    }
    std::vector<unsigned char> gray((size_t)src->width * src->height);
    size_t dark = 0;
    for (size_t i = 0; i < gray.size(); ++i) {
        const unsigned char* p = &src->bgra[i * 4];
        gray[i] = (unsigned char)((p[2] * 77 + p[1] * 150 + p[0] * 29) >> 8);
        dark += gray[i] < 110;
    }
    if (dark > gray.size() / 2)  // dark theme: the model was trained on dark text on light
        for (auto& g : gray) g = (unsigned char)(255 - g);

    engine.api.SetImage(gray.data(), src->width, src->height, 1, src->width);
    engine.api.SetSourceResolution(192);
    if (engine.api.Recognize(nullptr) != 0) { error = "OCR failed"; return false; }
    const double sx = (double)img.width / src->width, sy = (double)img.height / src->height;
    std::unique_ptr<tesseract::ResultIterator> it(engine.api.GetIterator());
    if (it) {
        tools::screen::Line line;
        do {
            if (it->IsAtBeginningOf(tesseract::RIL_TEXTLINE) && !line.empty()) {
                lines.push_back(std::move(line));
                line.clear();
            }
            std::unique_ptr<char[]> text(it->GetUTF8Text(tesseract::RIL_WORD));
            int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            if (!text || !*text.get() || it->Confidence(tesseract::RIL_WORD) < 30 ||
                !it->BoundingBox(tesseract::RIL_WORD, &x1, &y1, &x2, &y2))
                continue;
            line.push_back({text.get(), x1 * sx, y1 * sy, (x2 - x1) * sx, (y2 - y1) * sy});
        } while (it->Next(tesseract::RIL_WORD));
        if (!line.empty()) lines.push_back(std::move(line));
    }
    engine.api.Clear();
    // Sparse text comes in no useful order: rows from top to bottom, each from left to right.
    auto middle = [](const tools::screen::Line& l) { return l.front().y + l.front().h / 2; };
    std::sort(lines.begin(), lines.end(), [&](const auto& a, const auto& b) { return middle(a) < middle(b); });
    for (size_t first = 0, next = 0; first < lines.size(); first = next) {
        const double limit = middle(lines[first]) + lines[first].front().h / 2;
        for (next = first + 1; next < lines.size() && middle(lines[next]) < limit;) ++next;
        std::sort(lines.begin() + (long)first, lines.begin() + (long)next,
                  [](const auto& a, const auto& b) { return a.front().x < b.front().x; });
    }
    return true;
}

}  // namespace vc::capture::posix
