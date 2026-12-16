// The board's YM2151: ymfm's chip with read-only access to its engine, so the
// host-only hi-res FM renderer can observe operator state after each sample.
// Same constructor, same generation; nothing here changes the chip's output.
#pragma once

#include <cstdint>

#include "ymfm_opm.h"

namespace stv::snd {

class YmChip : public ymfm::ym2151 {
public:
    using ymfm::ym2151::ym2151;
    fm_engine& engine() { return m_fm; }
    // Advance the engine's low-8-bit clock counter by `samples` clocks the chip did not run.
    // Identical to a save_restore round trip with the counter byte patched (what
    // Board::ym_catch_up_clocks did on every timer-B mode write): that round trip restores
    // every other field unchanged and its restore invalidates the channel caches.
    void add_unclocked(std::uint64_t samples) {
        std::uint8_t& total = m_fm.*TotalClocks::member;
        total = std::uint8_t(total + samples);
        m_fm.invalidate_caches();
    }

private:
    // fm_engine_base keeps m_total_clocks protected and offers no setter; a pointer to the member
    // formed through a derived class names it without modifying the vendored ymfm sources.
    struct TotalClocks : fm_engine {
        static constexpr std::uint8_t fm_engine::*member = &TotalClocks::m_total_clocks;
    };
};

}  // namespace stv::snd
