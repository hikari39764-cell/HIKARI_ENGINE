#include "Editor/Preview/HIKARI_ContactSheet.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <DirectXTex.h>

#include "Core/Text/HIKARI_UtfPath.h"
#include "Editor/Commands/HIKARI_EditorOperationContext.h"

namespace HIKARI::EDITOR {
namespace {

constexpr uint32_t kMaximumSheetSide = 8192u;
// コマの間と外側の余白（画素）。
constexpr uint32_t kSheetGap = 4u;
constexpr DXGI_FORMAT kPixelFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
constexpr uint32_t kBackgroundColor = 0xFF181818u;
constexpr uint32_t kMissingCellColor = 0xFF404040u;

// WIC を使う間だけ COM を初期化する。別のモードで初期化済みなら、そのまま使う。
class ComScope {
public:
    ComScope() : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(result_))
            CoUninitialize();
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
    bool Usable() const { return SUCCEEDED(result_) || result_ == RPC_E_CHANGED_MODE; }

private:
    HRESULT result_;
};

// 文字を書く GDI の持ち物。どの返り方でも、選択を戻してから消す。
struct GdiCanvas {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HFONT font = nullptr;
    HGDIOBJ previousBitmap = nullptr;
    HGDIOBJ previousFont = nullptr;

    GdiCanvas() = default;
    GdiCanvas(const GdiCanvas&) = delete;
    GdiCanvas& operator=(const GdiCanvas&) = delete;
    ~GdiCanvas() {
        if (dc != nullptr) {
            if (previousFont != nullptr)
                SelectObject(dc, previousFont);
            if (previousBitmap != nullptr)
                SelectObject(dc, previousBitmap);
            DeleteDC(dc);
        }
        if (font != nullptr)
            DeleteObject(font);
        if (bitmap != nullptr)
            DeleteObject(bitmap);
    }
};

struct SheetGeometry {
    uint32_t columns = 1u;
    uint32_t rows = 1u;
    uint64_t width = 0u;
    uint64_t height = 0u;
};

SheetGeometry ComputeGeometry(size_t count, uint32_t requestedColumns, uint32_t cellWidth, uint32_t cellHeight) {
    SheetGeometry geometry{};
    const size_t automatic = static_cast<size_t>(std::ceil(std::sqrt(static_cast<double>(count))));
    geometry.columns = static_cast<uint32_t>(
        std::clamp<size_t>(requestedColumns != 0u ? requestedColumns : automatic, size_t{1}, count));
    geometry.rows = static_cast<uint32_t>((count + geometry.columns - 1u) / geometry.columns);
    geometry.width = uint64_t{geometry.columns} * (uint64_t{cellWidth} + kSheetGap) + kSheetGap;
    geometry.height = uint64_t{geometry.rows} * (uint64_t{cellHeight} + kSheetGap) + kSheetGap;
    return geometry;
}

// 画像を読み、crop の範囲を切り出して BGRA8 にする。読めなければ false。
bool LoadCropped(const std::filesystem::path& path, const std::array<float, 4>& crop, DirectX::ScratchImage& cropped) {
    DirectX::ScratchImage loaded;
    if (FAILED(DirectX::LoadFromWICFile(path.c_str(), DirectX::WIC_FLAGS_IGNORE_SRGB, nullptr, loaded)))
        return false;
    const DirectX::Image* source = loaded.GetImage(0, 0, 0);
    DirectX::ScratchImage converted;
    if (source != nullptr && source->format != kPixelFormat) {
        if (FAILED(DirectX::Convert(*source, kPixelFormat, DirectX::TEX_FILTER_DEFAULT, DirectX::TEX_THRESHOLD_DEFAULT,
                                    converted)))
            return false;
        source = converted.GetImage(0, 0, 0);
    }
    if (source == nullptr || source->width == 0u || source->height == 0u)
        return false;
    // 割合を画素の範囲にする。最低 1 画素、画像の中に収める。
    const auto cut = [](float start, float length, size_t total, size_t& offset, size_t& size) {
        const double scale = static_cast<double>(total);
        offset = (std::min)(static_cast<size_t>(std::llround(std::clamp(static_cast<double>(start), 0.0, 1.0) * scale)),
                            total - 1u);
        size = std::clamp<size_t>(
            static_cast<size_t>(std::llround(std::clamp(static_cast<double>(length), 0.0, 1.0) * scale)), size_t{1},
            total - offset);
    };
    DirectX::Rect rect{};
    cut(crop[0], crop[2], source->width, rect.x, rect.w);
    cut(crop[1], crop[3], source->height, rect.y, rect.h);
    if (FAILED(cropped.Initialize2D(kPixelFormat, rect.w, rect.h, 1, 1)))
        return false;
    return SUCCEEDED(
        DirectX::CopyRectangle(*source, rect, *cropped.GetImage(0, 0, 0), DirectX::TEX_FILTER_DEFAULT, 0, 0));
}

std::wstring ToWide(const std::string& text) {
    if (text.empty())
        return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(size > 0 ? static_cast<size_t>(size) : 0u, L'\0');
    if (size > 0)
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
    return wide;
}

} // namespace

nlohmann::json ContactSheetSchema() {
    return {{"type", "object"},
            {"additionalProperties", false},
            {"properties",
             {{"columns", {{"type", "integer"}, {"minimum", 1}, {"maximum", 16}}},
              {"crop",
               {{"type", "array"},
                {"items", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
                {"minItems", 4},
                {"maxItems", 4}}},
              {"cellWidth", {{"type", "integer"}, {"minimum", 64}, {"maximum", 1920}}}}}};
}

bool ReadContactSheetLayout(const nlohmann::json& value, ContactSheetLayout& layout, std::string& error) {
    layout = {};
    layout.columns = value.value("columns", layout.columns);
    layout.cellWidth = value.value("cellWidth", layout.cellWidth);
    if (const auto crop = value.find("crop"); crop != value.end()) {
        for (size_t index = 0u; index < layout.crop.size(); ++index)
            layout.crop[index] = (*crop)[index].get<float>();
    }
    // 割合の足し算の丸め誤差（0.3 + 0.7 など）は許す。
    constexpr float kTolerance = 1.0e-4f;
    if (layout.crop[2] <= 0.0f || layout.crop[3] <= 0.0f) {
        error = "crop width and height must be greater than 0.";
        return false;
    }
    if (layout.crop[0] + layout.crop[2] > 1.0f + kTolerance || layout.crop[1] + layout.crop[3] > 1.0f + kTolerance) {
        error = "crop x + width and y + height must not exceed 1.";
        return false;
    }
    return true;
}

EditorOperationResult WriteContactSheet(std::span<const ContactSheetCell> cells, const ContactSheetLayout& layout,
                                        const std::filesystem::path& output) {
    if (cells.empty())
        return OperationFailure("CONTACT_SHEET_EMPTY", "There are no captures to put on a contact sheet.");
    const ComScope com;
    if (!com.Usable())
        return OperationFailure("CONTACT_SHEET_FAILED", "COM could not be initialized for image decoding.");

    // 画像を一枚ずつ読んで一コマの大きさにし、大きい画像は手元に残さない。一コマの高さは最初に読めた画像の縦横比から。
    const uint32_t cellWidth = (std::max)(layout.cellWidth, 1u);
    uint32_t cellHeight = 0u;
    SheetGeometry geometry{};
    std::vector<DirectX::ScratchImage> pixels(cells.size());
    std::vector<bool> present(cells.size(), false);
    for (size_t index = 0u; index < cells.size(); ++index) {
        DirectX::ScratchImage cropped;
        if (!LoadCropped(cells[index].image, layout.crop, cropped))
            continue;
        const DirectX::Image& source = *cropped.GetImage(0, 0, 0);
        if (cellHeight == 0u) {
            cellHeight = static_cast<uint32_t>(
                (std::max)(std::llround(static_cast<double>(cellWidth) * static_cast<double>(source.height) /
                                        static_cast<double>(source.width)),
                           1ll));
            geometry = ComputeGeometry(cells.size(), layout.columns, cellWidth, cellHeight);
            if (geometry.width > kMaximumSheetSide || geometry.height > kMaximumSheetSide)
                return OperationFailure("CONTACT_SHEET_TOO_LARGE",
                                        "The contact sheet would be " + std::to_string(geometry.width) + "x" +
                                            std::to_string(geometry.height) + " pixels, over the " +
                                            std::to_string(kMaximumSheetSide) +
                                            " pixel limit; use a smaller cellWidth, fewer columns or a crop.");
        }
        if (source.width == cellWidth && source.height == cellHeight) {
            pixels[index] = std::move(cropped);
        } else {
            // 縮める時は平均で、広げる時は線形で。
            const DirectX::TEX_FILTER_FLAGS filter =
                (cellWidth < source.width ? DirectX::TEX_FILTER_BOX : DirectX::TEX_FILTER_LINEAR) |
                DirectX::TEX_FILTER_SEPARATE_ALPHA;
            if (FAILED(DirectX::Resize(source, cellWidth, cellHeight, filter, pixels[index])))
                continue;
        }
        present[index] = true;
    }
    if (cellHeight == 0u)
        return OperationFailure("CONTACT_SHEET_EMPTY", "None of the capture images could be read.");

    // 画布は 32bpp の DIB（文字は GDI で書く）。
    const int sheetWidth = static_cast<int>(geometry.width);
    const int sheetHeight = static_cast<int>(geometry.height);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = sheetWidth;
    info.bmiHeader.biHeight = -sheetHeight;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    GdiCanvas canvas;
    void* bits = nullptr;
    canvas.bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (canvas.bitmap == nullptr || bits == nullptr)
        return OperationFailure("CONTACT_SHEET_FAILED", "The contact sheet canvas could not be created.");
    auto* sheet = static_cast<uint32_t*>(bits);
    const size_t sheetStride = static_cast<size_t>(sheetWidth);
    std::fill(sheet, sheet + sheetStride * static_cast<size_t>(sheetHeight), kBackgroundColor);

    const auto cellOrigin = [&](size_t index, uint32_t& left, uint32_t& top) {
        left = kSheetGap + static_cast<uint32_t>(index % geometry.columns) * (cellWidth + kSheetGap);
        top = kSheetGap + static_cast<uint32_t>(index / geometry.columns) * (cellHeight + kSheetGap);
    };
    for (size_t index = 0u; index < cells.size(); ++index) {
        uint32_t left = 0u, top = 0u;
        cellOrigin(index, left, top);
        for (uint32_t row = 0u; row < cellHeight; ++row) {
            uint32_t* destination = sheet + (static_cast<size_t>(top) + row) * sheetStride + left;
            if (present[index]) {
                const DirectX::Image& image = *pixels[index].GetImage(0, 0, 0);
                std::copy_n(reinterpret_cast<const uint32_t*>(image.pixels + static_cast<size_t>(row) * image.rowPitch),
                            cellWidth, destination);
            } else {
                std::fill_n(destination, cellWidth, kMissingCellColor);
            }
        }
    }

    // 各コマの左上に label。GDI が文字の画素の alpha を 0 にするので、書き終えてから全体を不透明にする。
    canvas.dc = CreateCompatibleDC(nullptr);
    if (canvas.dc == nullptr)
        return OperationFailure("CONTACT_SHEET_FAILED", "The contact sheet text surface could not be created.");
    canvas.previousBitmap = SelectObject(canvas.dc, canvas.bitmap);
    // 見出しの文字の高さは一コマの高さの 1/10。長い見出し（「機位 · 時刻 · alpha」など）が切れないよう、
    // 一番長い見出しが一コマの幅に収まる高さまで小さくする（等幅の字の幅は高さの約 0.6 倍、最小 10）。
    size_t longestLabel = 1u;
    for (size_t index = 0u; index < cells.size(); ++index)
        longestLabel = (std::max)(
            longestLabel, ToWide(present[index] ? cells[index].label : cells[index].label + " (missing)").size());
    const int preferredFontHeight = (std::max)(12, static_cast<int>(cellHeight) / 10);
    const int fittedFontHeight =
        static_cast<int>(static_cast<double>(cellWidth) / (0.6 * static_cast<double>(longestLabel)));
    canvas.font = CreateFontW(-(std::max)(10, (std::min)(preferredFontHeight, fittedFontHeight)), 0, 0, 0, FW_BOLD,
                              FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              ANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    if (canvas.font != nullptr)
        canvas.previousFont = SelectObject(canvas.dc, canvas.font);
    SetBkMode(canvas.dc, OPAQUE);
    SetBkColor(canvas.dc, RGB(0, 0, 0));
    SetTextColor(canvas.dc, RGB(255, 255, 255));
    for (size_t index = 0u; index < cells.size(); ++index) {
        const std::wstring label = ToWide(present[index] ? cells[index].label : cells[index].label + " (missing)");
        if (label.empty())
            continue;
        uint32_t left = 0u, top = 0u;
        cellOrigin(index, left, top);
        const RECT clip{static_cast<LONG>(left), static_cast<LONG>(top), static_cast<LONG>(left + cellWidth),
                        static_cast<LONG>(top + cellHeight)};
        ExtTextOutW(canvas.dc, clip.left + 4, clip.top + 4, ETO_CLIPPED, &clip, label.c_str(),
                    static_cast<UINT>(label.size()), nullptr);
    }
    GdiFlush();
    for (uint32_t* pixel = sheet; pixel != sheet + sheetStride * static_cast<size_t>(sheetHeight); ++pixel)
        *pixel |= 0xFF000000u;

    std::error_code directoryError;
    if (output.has_parent_path())
        std::filesystem::create_directories(output.parent_path(), directoryError);
    if (directoryError)
        return OperationFailure("CONTACT_SHEET_FAILED", "Could not create " + TEXT::PathToUtf8(output.parent_path()) +
                                                            ": " + directoryError.message());
    const DirectX::Image image{static_cast<size_t>(sheetWidth),
                               static_cast<size_t>(sheetHeight),
                               kPixelFormat,
                               sheetStride * 4u,
                               sheetStride * 4u * static_cast<size_t>(sheetHeight),
                               static_cast<uint8_t*>(bits)};
    if (FAILED(DirectX::SaveToWICFile(image, DirectX::WIC_FLAGS_FORCE_SRGB,
                                      DirectX::GetWICCodec(DirectX::WIC_CODEC_PNG), output.c_str())))
        return OperationFailure("CONTACT_SHEET_FAILED", "Could not write " + TEXT::PathToUtf8(output) + ".");
    return OperationOk("Contact sheet written.", {{"path", TEXT::PathToUtf8(output)},
                                                  {"width", sheetWidth},
                                                  {"height", sheetHeight},
                                                  {"columns", geometry.columns},
                                                  {"rows", geometry.rows},
                                                  {"cells", cells.size()}});
}

} // namespace HIKARI::EDITOR
