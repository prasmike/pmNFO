#include "pmnfo/shell/png_export.h"

#include "pmnfo/shell/document_view.h"

#include <d2d1.h>
#include <dwrite.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <sstream>
#include <string>

namespace pmnfo {
namespace {

template <typename T> struct ComRelease {
    void operator()(T* ptr) const noexcept {
        if (ptr != nullptr) {
            ptr->Release();
        }
    }
};
// unique_ptr-based COM owner (supports release()/reset(raw) used by the PNG writer).
template <typename T> using UniqueCom = std::unique_ptr<T, ComRelease<T>>;

// Rows rendered per pass; bounds memory use and stays far below Direct2D's bitmap size limit.
// A multiple of the CRT scanline period (3 px), so the raster continues across bands.
constexpr UINT band_height_px = 2046;
constexpr std::uint64_t max_export_height_px = 1000000;

std::wstring describe_failure(const wchar_t* what, HRESULT hr) {
    std::wostringstream text;
    text << what << L" (HRESULT 0x" << std::hex << static_cast<unsigned long>(hr) << L")";
    return text.str();
}

// Initializes COM for the calling thread when needed and balances it on destruction.
class ComApartment {
  public:
    ComApartment() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        owns_ = SUCCEEDED(hr);
        usable_ = owns_ || hr == RPC_E_CHANGED_MODE;
    }
    ~ComApartment() {
        if (owns_) {
            CoUninitialize();
        }
    }
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

    bool usable() const noexcept {
        return usable_;
    }

  private:
    bool owns_ = false;
    bool usable_ = false;
};

UniqueCom<IWICImagingFactory> create_wic_factory() {
    IWICImagingFactory* raw = nullptr;
    if (FAILED(CoCreateInstance(
            CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&raw)))) {
        return nullptr;
    }
    return UniqueCom<IWICImagingFactory>(raw);
}

// Streams scan lines into a PNG file; removes the file unless commit() succeeded.
class PngWriter {
  public:
    PngWriter(IWICImagingFactory* wic, const wchar_t* path) : wic_(wic), path_(path) {}
    ~PngWriter() {
        if (file_created_ && !committed_) {
            frame_.reset();
            encoder_.reset();
            stream_.reset(); // closes the file handle before deleting it
            DeleteFileW(path_);
        }
    }
    PngWriter(const PngWriter&) = delete;
    PngWriter& operator=(const PngWriter&) = delete;

    bool begin(UINT width, UINT height, std::wstring& error) {
        IWICStream* stream = nullptr;
        HRESULT hr = wic_->CreateStream(&stream);
        stream_.reset(stream);
        if (FAILED(hr) || stream == nullptr) {
            error = describe_failure(L"Could not create an image stream", hr);
            return false;
        }
        hr = stream->InitializeFromFilename(path_, GENERIC_WRITE);
        if (FAILED(hr)) {
            error = describe_failure(L"Could not open the output file for writing", hr);
            return false;
        }
        file_created_ = true;
        return create_frame(width, height, error);
    }

    bool write_rows(BYTE* pixels, UINT stride, UINT rows, std::wstring& error) {
        const HRESULT hr = frame_->WritePixels(rows, stride, stride * rows, pixels);
        if (FAILED(hr)) {
            error = describe_failure(L"Could not encode image rows", hr);
            return false;
        }
        return true;
    }

    bool commit(std::wstring& error) {
        HRESULT hr = frame_->Commit();
        if (SUCCEEDED(hr)) {
            hr = encoder_->Commit();
        }
        if (FAILED(hr)) {
            error = describe_failure(L"Could not finish writing the PNG file", hr);
            return false;
        }
        frame_.reset();
        encoder_.reset();
        stream_.reset();
        committed_ = true;
        return true;
    }

  private:
    bool create_frame(UINT width, UINT height, std::wstring& error) {
        IWICBitmapEncoder* encoder = nullptr;
        HRESULT hr = wic_->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
        encoder_.reset(encoder);
        if (SUCCEEDED(hr)) {
            hr = encoder->Initialize(stream_.get(), WICBitmapEncoderNoCache);
        }
        IWICBitmapFrameEncode* frame = nullptr;
        if (SUCCEEDED(hr)) {
            hr = encoder->CreateNewFrame(&frame, nullptr);
            frame_.reset(frame);
        }
        if (SUCCEEDED(hr)) {
            hr = frame->Initialize(nullptr);
        }
        if (SUCCEEDED(hr)) {
            hr = frame->SetSize(width, height);
        }
        // Rendered content is fully opaque, so premultiplied BGRA pixels equal straight BGRA.
        WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
        if (SUCCEEDED(hr)) {
            hr = frame->SetPixelFormat(&format);
        }
        if (FAILED(hr)) {
            error = describe_failure(L"Could not create the PNG encoder", hr);
            return false;
        }
        if (!IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA)) {
            error = L"The PNG encoder does not support 32-bit BGRA pixels.";
            return false;
        }
        return true;
    }

    IWICImagingFactory* wic_;
    const wchar_t* path_;
    UniqueCom<IWICStream> stream_;
    UniqueCom<IWICBitmapEncoder> encoder_;
    UniqueCom<IWICBitmapFrameEncode> frame_;
    bool file_created_ = false;
    bool committed_ = false;
};

bool append_bitmap_rows(
    IWICBitmap* bitmap, UINT width, UINT rows, PngWriter& writer, std::wstring& error) {
    const WICRect rect = {0, 0, static_cast<INT>(width), static_cast<INT>(rows)};
    IWICBitmapLock* raw_lock = nullptr;
    HRESULT hr = bitmap->Lock(&rect, WICBitmapLockRead, &raw_lock);
    const UniqueCom<IWICBitmapLock> lock(raw_lock);
    UINT stride = 0;
    UINT size = 0;
    BYTE* data = nullptr;
    if (SUCCEEDED(hr)) {
        hr = lock->GetStride(&stride);
    }
    if (SUCCEEDED(hr)) {
        hr = lock->GetDataPointer(&size, &data);
    }
    if (FAILED(hr) || data == nullptr) {
        error = describe_failure(L"Could not read rendered pixels", hr);
        return false;
    }
    const std::uint64_t needed = static_cast<std::uint64_t>(stride) * (rows - 1U) + width * 4ULL;
    if (stride < width * 4U || size < needed) {
        error = L"Rendered pixel buffer has an unexpected layout.";
        return false;
    }
    return writer.write_rows(data, stride, rows, error);
}

struct BandTarget {
    UniqueCom<ID2D1Factory> d2d;
    UniqueCom<IDWriteFactory> dwrite;
    UniqueCom<IWICBitmap> bitmap;
    UniqueCom<ID2D1RenderTarget> target;
};

const D2D1_RENDER_TARGET_PROPERTIES& band_target_props() {
    // WIC bitmap render targets only support software rendering; 96 DPI keeps 1 DIP = 1 px.
    static const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f,
        96.0f);
    return props;
}

// Largest bitmap side the software target supports, read from a 1x1 probe target so the
// full-width band is never allocated for a document that cannot be exported (0 = unknown).
UINT max_band_width(IWICImagingFactory* wic, ID2D1Factory* d2d) {
    IWICBitmap* probe_raw = nullptr;
    if (FAILED(wic->CreateBitmap(
            1, 1, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &probe_raw))) {
        return 0;
    }
    const UniqueCom<IWICBitmap> probe(probe_raw);
    ID2D1RenderTarget* target_raw = nullptr;
    if (FAILED(d2d->CreateWicBitmapRenderTarget(probe.get(), band_target_props(), &target_raw))) {
        return 0;
    }
    const UniqueCom<ID2D1RenderTarget> target(target_raw);
    return target->GetMaximumBitmapSize();
}

bool create_band_target(
    IWICImagingFactory* wic, UINT width, UINT band_h, BandTarget& out, std::wstring& error) {
    ID2D1Factory* d2d = nullptr;
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                   __uuidof(ID2D1Factory),
                                   nullptr,
                                   reinterpret_cast<void**>(&d2d));
    out.d2d.reset(d2d);
    IDWriteFactory* dwrite = nullptr;
    if (SUCCEEDED(hr)) {
        hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                                 __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(&dwrite));
        out.dwrite.reset(dwrite);
    }
    if (SUCCEEDED(hr)) {
        const UINT max_width = max_band_width(wic, d2d);
        if (max_width > 0 && width > max_width) {
            error = L"The document is too wide to export (" + std::to_wstring(width) +
                    L" px; maximum " + std::to_wstring(max_width) + L" px).";
            return false;
        }
    }
    IWICBitmap* bitmap = nullptr;
    if (SUCCEEDED(hr)) {
        hr = wic->CreateBitmap(
            width, band_h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap);
        out.bitmap.reset(bitmap);
    }
    ID2D1RenderTarget* target = nullptr;
    if (SUCCEEDED(hr)) {
        hr = d2d->CreateWicBitmapRenderTarget(bitmap, band_target_props(), &target);
        out.target.reset(target);
    }
    if (FAILED(hr) || target == nullptr) {
        error = describe_failure(L"Could not create the Direct2D export surface", hr);
        return false;
    }
    if (width > target->GetMaximumBitmapSize()) {
        error = L"The document is too wide to export (" + std::to_wstring(width) +
                L" px; maximum " + std::to_wstring(target->GetMaximumBitmapSize()) + L" px).";
        return false;
    }
    return true;
}

// The static effects stay; transient ones (motion, glitches, reveal, sparkles, audio and water
// ripples) are left out of a still image.
Settings export_settings(const Settings& current) {
    Settings s = current;
    s.fx_auto_scroll = false;
    s.fx_sparkle = false;
    s.fx_matrix_reveal = false;
    s.fx_vhs_glitch = false;
    s.fx_audio_pulse = false;
    s.fx_bad_dreams = false;
    s.fx_playing_with_water = false;
    return s;
}

bool render_bands(ShellDocumentView& view,
                  const ThemeColors& theme,
                  BandTarget& band,
                  UINT width,
                  UINT height,
                  PngWriter& writer,
                  std::wstring& error) {
    const D2D1_COLOR_F clear_color =
        to_d2d_color(resolve_content_colors(view.settings(), theme).bg, 1.0f);
    for (UINT top = 0; top < height; top += band_height_px) {
        const UINT rows = std::min(band_height_px, height - top);
        band.target->BeginDraw();
        band.target->Clear(clear_color);
        view.render(band.target.get(),
                    band.dwrite.get(),
                    theme,
                    static_cast<float>(width),
                    0.0f,
                    static_cast<float>(rows),
                    0.0f,
                    static_cast<float>(top),
                    false);
        const HRESULT hr = band.target->EndDraw();
        if (FAILED(hr)) {
            error = describe_failure(L"Rendering the document failed", hr);
            return false;
        }
        if (!append_bitmap_rows(band.bitmap.get(), width, rows, writer, error)) {
            return false;
        }
    }
    return true;
}

} // namespace

bool export_document_png(const Document& doc,
                         const Settings& settings,
                         const ThemeColors& theme,
                         const ExportEffects& effects,
                         const wchar_t* out_path,
                         std::wstring& error) {
    error.clear();
    if (out_path == nullptr || out_path[0] == L'\0') {
        error = L"No output file was specified.";
        return false;
    }
    const ComApartment com;
    const UniqueCom<IWICImagingFactory> wic = com.usable() ? create_wic_factory() : nullptr;
    if (!wic) {
        error = L"The Windows Imaging Component is not available.";
        return false;
    }

    ShellDocumentView view;
    view.set_settings(export_settings(settings));
    view.set_effect_background(effects.background);
    view.set_effect_time(effects.time);
    view.set_document(doc);
    // System fonts: measure the drawn advance first, otherwise the width uses the bitmap cell
    // and leaves a wide empty margin on the right. The shared factory is the one the bands use.
    IDWriteFactory* metrics_dwrite = nullptr;
    if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                                      __uuidof(IDWriteFactory),
                                      reinterpret_cast<IUnknown**>(&metrics_dwrite)))) {
        const UniqueCom<IDWriteFactory> owned(metrics_dwrite);
        view.prepare_text_metrics(owned.get());
    }
    const double width_px = std::ceil(static_cast<double>(view.content_width()));
    const double height_px = std::ceil(static_cast<double>(view.content_height()));
    if (width_px < 1.0 || height_px < 1.0 ||
        height_px > static_cast<double>(max_export_height_px)) {
        error = L"The document size is not exportable.";
        return false;
    }
    const UINT width = static_cast<UINT>(width_px);
    const UINT height = static_cast<UINT>(height_px);
    view.set_export_frame(static_cast<float>(width), static_cast<float>(height));

    BandTarget band;
    if (!create_band_target(wic.get(), width, std::min(band_height_px, height), band, error)) {
        return false;
    }
    PngWriter writer(wic.get(), out_path);
    return writer.begin(width, height, error) &&
           render_bands(view, theme, band, width, height, writer, error) && writer.commit(error);
}

bool write_wic_bitmap_png(IWICImagingFactory* wic,
                          IWICBitmap* bitmap,
                          const wchar_t* out_path,
                          std::wstring& error) {
    error.clear();
    if (wic == nullptr || bitmap == nullptr || out_path == nullptr || out_path[0] == L'\0') {
        error = L"Invalid PNG export arguments.";
        return false;
    }
    UINT width = 0;
    UINT height = 0;
    const HRESULT hr = bitmap->GetSize(&width, &height);
    if (FAILED(hr) || width == 0 || height == 0) {
        error = describe_failure(L"Could not query the bitmap size", hr);
        return false;
    }
    PngWriter writer(wic, out_path);
    return writer.begin(width, height, error) &&
           append_bitmap_rows(bitmap, width, height, writer, error) && writer.commit(error);
}

} // namespace pmnfo
