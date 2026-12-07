#include "pmnfo/shell/font_loader.h"

#include "resource_ids.h"

#include <windows.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace pmnfo {
namespace {

constexpr std::array<UINT, 9> embedded_font_resource_ids = {IDR_FONT_CASCADIA,
                                                            IDR_FONT_JETBRAINS,
                                                            IDR_FONT_MONASPACE,
                                                            IDR_FONT_IBMPLEX,
                                                            IDR_FONT_ANONYMOUS,
                                                            IDR_FONT_COMIC,
                                                            IDR_FONT_FANTASQUE,
                                                            IDR_FONT_FIRACODE,
                                                            IDR_FONT_MESLO};

struct ResourceBlob {
    const void* data = nullptr;
    UINT64 size = 0;
};

ResourceBlob load_font_resource_blob(UINT resource_id) noexcept {
    HMODULE mod = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(resource_id), MAKEINTRESOURCEW(10));
    if (res == nullptr) {
        return {};
    }
    HGLOBAL loaded = LoadResource(mod, res);
    if (loaded == nullptr) {
        return {};
    }
    const void* ptr = LockResource(loaded);
    const DWORD sz = SizeofResource(mod, res);
    if (ptr == nullptr || sz == 0) {
        return {};
    }
    return {ptr, static_cast<UINT64>(sz)};
}

class MemoryFontFileStream final : public IDWriteFontFileStream {
  public:
    MemoryFontFileStream(const void* data, UINT64 size) noexcept : data_(data), size_(size) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (out == nullptr) {
            return E_INVALIDARG;
        }
        if (riid == IID_IUnknown || riid == __uuidof(IDWriteFontFileStream)) {
            *out = this;
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++ref_count_;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG next = --ref_count_;
        if (next == 0) {
            delete this;
        }
        return next;
    }

    HRESULT STDMETHODCALLTYPE ReadFileFragment(const void** fragment_start,
                                               UINT64 file_offset,
                                               UINT64 fragment_size,
                                               void** fragment_context) override {
        if (fragment_start == nullptr || fragment_context == nullptr) {
            return E_INVALIDARG;
        }
        if (file_offset > size_ || fragment_size > size_ - file_offset) {
            *fragment_start = nullptr;
            *fragment_context = nullptr;
            return E_FAIL;
        }
        *fragment_start = static_cast<const std::uint8_t*>(data_) + file_offset;
        *fragment_context = nullptr;
        return S_OK;
    }

    void STDMETHODCALLTYPE ReleaseFileFragment(void* /*fragment_context*/) override {}

    HRESULT STDMETHODCALLTYPE GetFileSize(UINT64* file_size) override {
        if (file_size == nullptr) {
            return E_INVALIDARG;
        }
        *file_size = size_;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetLastWriteTime(UINT64* last_write_time) override {
        if (last_write_time == nullptr) {
            return E_INVALIDARG;
        }
        *last_write_time = 0;
        return E_NOTIMPL;
    }

  private:
    const void* data_ = nullptr;
    UINT64 size_ = 0;
    std::atomic<ULONG> ref_count_{1};
};

class MemoryFontFileLoader final : public IDWriteFontFileLoader {
  public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (out == nullptr) {
            return E_INVALIDARG;
        }
        if (riid == IID_IUnknown || riid == __uuidof(IDWriteFontFileLoader)) {
            *out = this;
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++ref_count_;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        return --ref_count_;
    }

    HRESULT STDMETHODCALLTYPE CreateStreamFromKey(const void* key,
                                                  UINT32 key_size,
                                                  IDWriteFontFileStream** stream) override {
        if (key == nullptr || key_size != sizeof(UINT) || stream == nullptr) {
            return E_INVALIDARG;
        }
        UINT res_id = 0;
        std::memcpy(&res_id, key, sizeof(UINT));
        const ResourceBlob blob = load_font_resource_blob(res_id);
        if (blob.data == nullptr || blob.size == 0) {
            *stream = nullptr;
            return E_FAIL;
        }
        *stream = new MemoryFontFileStream(blob.data, blob.size);
        return S_OK;
    }

  private:
    std::atomic<ULONG> ref_count_{1};
};

class MemoryFontFileEnumerator final : public IDWriteFontFileEnumerator {
  public:
    MemoryFontFileEnumerator(IDWriteFactory* factory, IDWriteFontFileLoader* loader) noexcept
        : factory_(factory), loader_(loader) {
        if (factory_ != nullptr) {
            factory_->AddRef();
        }
        if (loader_ != nullptr) {
            loader_->AddRef();
        }
    }

    ~MemoryFontFileEnumerator() {
        if (current_file_ != nullptr) {
            current_file_->Release();
        }
        if (loader_ != nullptr) {
            loader_->Release();
        }
        if (factory_ != nullptr) {
            factory_->Release();
        }
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (out == nullptr) {
            return E_INVALIDARG;
        }
        if (riid == IID_IUnknown || riid == __uuidof(IDWriteFontFileEnumerator)) {
            *out = this;
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++ref_count_;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG next = --ref_count_;
        if (next == 0) {
            delete this;
        }
        return next;
    }

    HRESULT STDMETHODCALLTYPE MoveNext(BOOL* has_current_file) override {
        if (has_current_file == nullptr) {
            return E_INVALIDARG;
        }
        if (current_file_ != nullptr) {
            current_file_->Release();
            current_file_ = nullptr;
        }
        while (next_index_ < embedded_font_resource_ids.size()) {
            const UINT res_id = embedded_font_resource_ids[next_index_++];
            const ResourceBlob blob = load_font_resource_blob(res_id);
            if (blob.data == nullptr) {
                continue;
            }
            const HRESULT hr = factory_->CreateCustomFontFileReference(
                &res_id, sizeof(res_id), loader_, &current_file_);
            if (SUCCEEDED(hr) && current_file_ != nullptr) {
                *has_current_file = TRUE;
                return S_OK;
            }
        }
        *has_current_file = FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetCurrentFontFile(IDWriteFontFile** font_file) override {
        if (font_file == nullptr) {
            return E_INVALIDARG;
        }
        if (current_file_ == nullptr) {
            *font_file = nullptr;
            return E_FAIL;
        }
        current_file_->AddRef();
        *font_file = current_file_;
        return S_OK;
    }

  private:
    IDWriteFactory* factory_ = nullptr;
    IDWriteFontFileLoader* loader_ = nullptr;
    IDWriteFontFile* current_file_ = nullptr;
    std::size_t next_index_ = 0;
    std::atomic<ULONG> ref_count_{1};
};

class MemoryFontCollectionLoader final : public IDWriteFontCollectionLoader {
  public:
    explicit MemoryFontCollectionLoader(IDWriteFontFileLoader* file_loader) noexcept
        : file_loader_(file_loader) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (out == nullptr) {
            return E_INVALIDARG;
        }
        if (riid == IID_IUnknown || riid == __uuidof(IDWriteFontCollectionLoader)) {
            *out = this;
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return ++ref_count_;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        return --ref_count_;
    }

    HRESULT STDMETHODCALLTYPE
    CreateEnumeratorFromKey(IDWriteFactory* factory,
                            const void* /*key*/,
                            UINT32 /*key_size*/,
                            IDWriteFontFileEnumerator** font_file_enumerator) override {
        if (factory == nullptr || font_file_enumerator == nullptr) {
            return E_INVALIDARG;
        }
        *font_file_enumerator = new MemoryFontFileEnumerator(factory, file_loader_);
        return S_OK;
    }

  private:
    IDWriteFontFileLoader* file_loader_ = nullptr;
    std::atomic<ULONG> ref_count_{1};
};

MemoryFontFileLoader g_file_loader;
MemoryFontCollectionLoader g_collection_loader(&g_file_loader);
IDWriteFontCollection* g_embedded_collection = nullptr;
IDWriteFactory* g_registered_factory = nullptr;

} // namespace

IDWriteFontCollection* get_embedded_font_collection(IDWriteFactory* write_factory) {
    if (write_factory == nullptr) {
        return nullptr;
    }
    if (g_embedded_collection != nullptr && g_registered_factory == write_factory) {
        return g_embedded_collection;
    }
    release_embedded_font_collection(g_registered_factory);

    write_factory->RegisterFontFileLoader(&g_file_loader);
    write_factory->RegisterFontCollectionLoader(&g_collection_loader);
    g_registered_factory = write_factory;

    const UINT32 key = 1;
    if (FAILED(write_factory->CreateCustomFontCollection(
            &g_collection_loader, &key, sizeof(key), &g_embedded_collection))) {
        g_embedded_collection = nullptr;
    }
    return g_embedded_collection;
}

void release_embedded_font_collection(IDWriteFactory* write_factory) noexcept {
    if (g_embedded_collection != nullptr) {
        g_embedded_collection->Release();
        g_embedded_collection = nullptr;
    }
    if (write_factory != nullptr && write_factory == g_registered_factory) {
        write_factory->UnregisterFontCollectionLoader(&g_collection_loader);
        write_factory->UnregisterFontFileLoader(&g_file_loader);
        g_registered_factory = nullptr;
    }
}

} // namespace pmnfo
