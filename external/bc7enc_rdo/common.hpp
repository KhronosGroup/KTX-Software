#pragma once

#include <cstdint>

// Copied from Basis Universal's basist::color_rgba. Even though this is the
// same as basist::color_rgba (minus some functions), using them
// interchangeably is probably undefined behavior (UB).
//
// Q. Why not use basist::color_rgba directly? This would require adding
//    Basis Universal as an external dependency to an otherwise
//    zero-dependency project. In case that is acceptable, color32 in rgbcx
//    can also be replaced (to some degree) by basist::color_rgba.

namespace ert {

template <typename S>
inline S
clamp(S value, S low, S high) {
    return (value < low) ? low : ((value > high) ? high : value);
}

struct color_rgba {
    uint8_t m_comps[4];

    inline const uint8_t& r() const { return m_comps[0]; }
    inline const uint8_t& g() const { return m_comps[1]; }
    inline const uint8_t& b() const { return m_comps[2]; }
    inline const uint8_t& a() const { return m_comps[3]; }

    inline uint8_t& r() { return m_comps[0]; }
    inline uint8_t& g() { return m_comps[1]; }
    inline uint8_t& b() { return m_comps[2]; }
    inline uint8_t& a() { return m_comps[3]; }

    inline color_rgba() { static_assert(sizeof(*this) == 4, "sizeof(*this) != 4"); }

    inline color_rgba(int y) { set(y); }

    inline color_rgba(int y, int na) { set(y, na); }

    inline color_rgba(int sr, int sg, int sb, int sa) { set(sr, sg, sb, sa); }

    void set_noclamp_rgba(uint32_t vr, uint32_t vg, uint32_t vb, uint32_t va) { set_noclamp(vr, vg, vb, va); }

    void set_rgb(const ert::color_rgba& other) {
        m_comps[0] = static_cast<uint8_t>(other.m_comps[0]);
        m_comps[1] = static_cast<uint8_t>(other.m_comps[1]);
        m_comps[2] = static_cast<uint8_t>(other.m_comps[2]);
    }

    inline color_rgba& set(int y) {
        m_comps[0] = static_cast<uint8_t>(clamp<int>(y, 0, 255));
        m_comps[1] = m_comps[0];
        m_comps[2] = m_comps[0];
        m_comps[3] = 255;
        return *this;
    }

    inline color_rgba& set(int y, int na) {
        m_comps[0] = static_cast<uint8_t>(clamp<int>(y, 0, 255));
        m_comps[1] = m_comps[0];
        m_comps[2] = m_comps[0];
        m_comps[3] = static_cast<uint8_t>(clamp<int>(na, 0, 255));
        return *this;
    }

    inline color_rgba& set_noclamp(int sr, int sg, int sb, int sa) {
        m_comps[0] = static_cast<uint8_t>(sr);
        m_comps[1] = static_cast<uint8_t>(sg);
        m_comps[2] = static_cast<uint8_t>(sb);
        m_comps[3] = static_cast<uint8_t>(sa);
        return *this;
    }

    inline color_rgba& set(int sr, int sg, int sb, int sa) {
        m_comps[0] = static_cast<uint8_t>(clamp<int>(sr, 0, 255));
        m_comps[1] = static_cast<uint8_t>(clamp<int>(sg, 0, 255));
        m_comps[2] = static_cast<uint8_t>(clamp<int>(sb, 0, 255));
        m_comps[3] = static_cast<uint8_t>(clamp<int>(sa, 0, 255));
        return *this;
    }

    inline bool operator==(const color_rgba& rhs) const {
        if (m_comps[0] != rhs.m_comps[0]) return false;
        if (m_comps[1] != rhs.m_comps[1]) return false;
        if (m_comps[2] != rhs.m_comps[2]) return false;
        if (m_comps[3] != rhs.m_comps[3]) return false;
        return true;
    }

    inline int get_601_luma() const {
        return (19595U * m_comps[0] + 38470U * m_comps[1] + 7471U * m_comps[2] + 32768U) >> 16U;
    }
    inline int get_709_luma() const {
        return (13938U * m_comps[0] + 46869U * m_comps[1] + 4729U * m_comps[2] + 32768U) >> 16U;
    }
    inline int get_luma(bool luma_601) const { return luma_601 ? get_601_luma() : get_709_luma(); }
};
};  // namespace ert
