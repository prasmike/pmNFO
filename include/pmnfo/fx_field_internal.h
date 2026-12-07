#pragma once

// Internals of fx_field.cpp exposed for its unit tests only.

#include "pmnfo/fx_field.h"

#include <climits>

namespace pmnfo::detail {

// fbm3 (three fx_noise octaves, rescaled) evaluated along one row: the y terms of each octave are
// computed once per row and the four lattice hashes of the last cell are reused while x stays in
// it. Every float operation equals fbm3's, so the results are bit-identical.
class RowNoise3 {
  public:
    void set_y(float y) noexcept;
    float at(float x) noexcept;

  private:
    struct Octave {
        float ty = 0.0f;
        int iy = 0;
        int last_ix = INT_MIN;
        float a = 0.0f;
        float b = 0.0f;
        float c = 0.0f;
        float d = 0.0f;
        void set_y(float y) noexcept;
        float at(float x) noexcept;
    };
    Octave o1_;
    Octave o2_;
    Octave o4_;
};

// The original per-sample fbm3.
float fbm3_value(float x, float y) noexcept;

// The original Summer Flames layer builders (generic per-sample paths), kept as references.
void build_fill_layer_generic(
    AnimatedEffect effect, const FxFrame& frame, int cols, int rows, FxLayer& out);
void build_flame_ghost_layer_reference(const FxFrame& frame, int cols, int rows, FxLayer& out);

} // namespace pmnfo::detail
