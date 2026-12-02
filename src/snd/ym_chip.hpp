// The board's YM2151: ymfm's chip with read-only access to its engine, so the
// host-only hi-res FM renderer can observe operator state after each sample.
// Same constructor, same generation; nothing here changes the chip's output.
#pragma once

#include "ymfm_opm.h"

namespace stv::snd {

class YmChip : public ymfm::ym2151 {
public:
    using ymfm::ym2151::ym2151;
    fm_engine& engine() { return m_fm; }
};

}  // namespace stv::snd
