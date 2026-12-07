#include "pmnfo/shell/offscreen_target.h"

namespace pmnfo {

bool create_wic_factory(ComPtr<IWICImagingFactory>& out) noexcept {
    return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,
                                      nullptr,
                                      CLSCTX_INPROC_SERVER,
                                      IID_IWICImagingFactory,
                                      out.put_void()));
}

bool create_d2d_factory(ComPtr<ID2D1Factory>& out) noexcept {
    return SUCCEEDED(D2D1CreateFactory(
        D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, out.put_void()));
}

bool create_dwrite_factory(ComPtr<IDWriteFactory>& out) noexcept {
    return SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                                         __uuidof(IDWriteFactory),
                                         reinterpret_cast<IUnknown**>(out.put())));
}

D2D1_RENDER_TARGET_PROPERTIES offscreen_target_properties(D2D1_RENDER_TARGET_TYPE type,
                                                          float dpi) noexcept {
    return D2D1::RenderTargetProperties(
        type,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        dpi,
        dpi);
}

bool create_wic_target(IWICImagingFactory* wic,
                       ID2D1Factory* d2d,
                       UINT width,
                       UINT height,
                       const D2D1_RENDER_TARGET_PROPERTIES& props,
                       ComPtr<IWICBitmap>& bitmap,
                       ComPtr<ID2D1RenderTarget>& target) noexcept {
    // A successful HRESULT always comes with the object, so the results need no null check.
    return wic != nullptr && d2d != nullptr &&
           SUCCEEDED(wic->CreateBitmap(
               width, height, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bitmap.put())) &&
           SUCCEEDED(d2d->CreateWicBitmapRenderTarget(bitmap.get(), props, target.put()));
}

} // namespace pmnfo
