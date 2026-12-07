#pragma once

#include <cstddef>
#include <utility>

namespace pmnfo {

// Minimal owning smart pointer for COM interfaces: releases the reference on destruction,
// is move-only, and exposes put() for APIs that return an interface through an out pointer.
template <typename T> class ComPtr {
  public:
    ComPtr() noexcept = default;
    ComPtr(std::nullptr_t) noexcept {}
    // Takes ownership of an already referenced pointer.
    explicit ComPtr(T* owned) noexcept : ptr_(owned) {}
    ~ComPtr() {
        reset();
    }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    ComPtr(ComPtr&& other) noexcept : ptr_(std::exchange(other.ptr_, nullptr)) {}
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = std::exchange(other.ptr_, nullptr);
        }
        return *this;
    }

    T* get() const noexcept {
        return ptr_;
    }
    T* operator->() const noexcept {
        return ptr_;
    }
    explicit operator bool() const noexcept {
        return ptr_ != nullptr;
    }

    // Releases the current reference and returns the address for an out parameter.
    T** put() noexcept {
        reset();
        return &ptr_;
    }
    // Same as put(), typed for APIs taking void** (such as QueryInterface-style factories).
    void** put_void() noexcept {
        return reinterpret_cast<void**>(put());
    }

    void reset() noexcept {
        if (ptr_ != nullptr) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

  private:
    T* ptr_ = nullptr;
};

} // namespace pmnfo
