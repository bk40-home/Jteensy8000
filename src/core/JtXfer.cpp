// =============================================================================
// JtXfer.cpp — performance transfer (protocol in JtXfer.h)
// =============================================================================
// Mirrors M-vance's mv_xfer.c message for message where the two overlap, so
// the same pages and files work against both.
//
// (c) 2026 Kris Bishop — MIT licensed.
// =============================================================================
#include "core/JtXfer.h"

#include <string.h>

#include "core/AudioConfig.h"   // JT_COLD

namespace JT {

namespace {

constexpr uint8_t kRoland  = 0x41;
constexpr uint8_t kModelHi = 0x00, kModelLo = 0x06;   // JP-8080
constexpr uint8_t kCmdRq1  = 0x11, kCmdDt1 = 0x12;
constexpr uint8_t kATemp   = 0x01, kAPerf = 0x03;
constexpr uint8_t kAreaCommon = 0x00, kAreaPartUp = 0x10, kAreaPartLo = 0x11;
constexpr uint8_t kAreaUpper  = 0x40, kAreaLower = 0x42;
constexpr uint8_t kAreaPerf   = 0x70, kAreaImage = 0x71, kAreaStore = 0x7F;
constexpr uint8_t kSizeCommon = 0x14;   // RQ1 size s0 = 20: commons only

// Roland: address + data + sum == 0 (mod 128)
uint8_t rolandSum(const uint8_t* a, size_t n)
{
    uint32_t s = 0;
    for (size_t i = 0; i < n; ++i) s += a[i];
    return static_cast<uint8_t>((128u - (s & 0x7Fu)) & 0x7Fu);
}

uint32_t get32(const uint8_t* p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

} // namespace

// -----------------------------------------------------------------------------
// Helpers
// -----------------------------------------------------------------------------

JT_COLD size_t JtXfer::pack7(const uint8_t* in, size_t n, uint8_t* out)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 7) {
        const size_t k = (n - i < 7) ? n - i : 7;
        uint8_t hi = 0;
        for (size_t j = 0; j < k; ++j)
            if (in[i + j] & 0x80u) hi = static_cast<uint8_t>(hi | (1u << j));
        out[o++] = hi;
        for (size_t j = 0; j < k; ++j) out[o++] = static_cast<uint8_t>(in[i + j] & 0x7Fu);
    }
    return o;
}

JT_COLD size_t JtXfer::unpack7(const uint8_t* in, size_t n, uint8_t* out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 8) {
        const uint8_t hi = in[i];
        const size_t k = (n - i - 1 < 7) ? n - i - 1 : 7;
        if (k == 0) return 0;                          // a group with no data: malformed
        for (size_t j = 0; j < k; ++j) {
            if (o >= cap) return 0;
            out[o++] = static_cast<uint8_t>((in[i + 1 + j] & 0x7Fu) | (((hi >> j) & 1u) << 7));
        }
    }
    return o;
}

JT_COLD size_t JtXfer::dt1(uint8_t* out, uint8_t a3, uint8_t a2, uint8_t a1, uint8_t a0,
                           const uint8_t* d, size_t len)
{
    size_t n = 0;
    out[n++] = 0xF0; out[n++] = kRoland; out[n++] = kDev; out[n++] = kModelHi;
    out[n++] = kModelLo; out[n++] = kCmdDt1;
    out[n++] = a3; out[n++] = a2; out[n++] = a1; out[n++] = a0;
    for (size_t i = 0; i < len; ++i) out[n++] = static_cast<uint8_t>(d[i] & 0x7Fu);
    out[n] = rolandSum(out + 6, n - 6); ++n;
    out[n++] = 0xF7;
    return n;
}

JT_COLD size_t JtXfer::rq1(uint8_t* out, uint8_t a3, uint8_t a2, uint8_t a1, uint8_t a0,
                           uint8_t s3, uint8_t s2, uint8_t s1, uint8_t s0)
{
    const uint8_t b[8] = { a3, a2, a1, a0, s3, s2, s1, s0 };
    size_t n = 0;
    out[n++] = 0xF0; out[n++] = kRoland; out[n++] = kDev; out[n++] = kModelHi;
    out[n++] = kModelLo; out[n++] = kCmdRq1;
    for (uint8_t x : b) out[n++] = x;
    out[n] = rolandSum(b, 8); ++n;
    out[n++] = 0xF7;
    return n;
}

// -----------------------------------------------------------------------------
// Construction
// -----------------------------------------------------------------------------

JT_COLD JtXfer::JtXfer(SlotStore& slots, XferHost& host, const char* version)
    : _slots(slots), _host(host)
{
    // "a.b.c" -> three numbers (as M-vance's mv_xfer_ident)
    uint32_t v = 0; size_t k = 0;
    for (size_t i = 0; version && version[i] && k < 3; ++i) {
        const char c = version[i];
        if (c >= '0' && c <= '9') { v = v * 10u + static_cast<uint32_t>(c - '0'); if (v > 127u) v = 127u; }
        else if (c == '.') { _ver[k++] = static_cast<uint8_t>(v); v = 0; }
        else break;
    }
    if (k < 3) _ver[k] = static_cast<uint8_t>(v);
    JpMap::initProgram(_temp);
    JpMap::initProgram(_jp.prog);
    JpMap::initProgram(_dumpProg);
}

// -----------------------------------------------------------------------------
// Receive
// -----------------------------------------------------------------------------

JT_COLD uint32_t JtXfer::rx(const uint8_t* body, size_t n, uint32_t nowMs)
{
    if (body == nullptr) return kNone;

    // Universal Device Inquiry: 7E dev 06 01
    if (n == 4 && body[0] == 0x7E && body[2] == 0x06 && body[3] == 0x01) {
        if (body[1] != 0x7F && body[1] != kDev) return kNone;
        _identDue = true;
        return kIdent;
    }

    // A JP-8080 message to us: 41 dev 00 06 cmd a3 a2 a1 a0 .. sum
    if (n < 11 || body[0] != kRoland || body[2] != kModelHi || body[3] != kModelLo)
        return kNone;
    for (size_t i = 1; i < n; ++i) if (body[i] > 0x7F) return kBad;
    if (rolandSum(body + 5, n - 6) != body[n - 1]) return kBad;

    const uint8_t* a = body + 5;
    if (body[4] == kCmdRq1) {
        if (n != 14) return kBad;
        const uint8_t* sz = body + 9;   // s3 s2 s1 s0
        bool temp = false;
        uint8_t slot = 0;
        if (a[0] == kAPerf && a[1] < SlotStore::kSlots) slot = a[1];
        else if (a[0] == kATemp && a[1] == 0x00) temp = true;
        else return kNone;

        _dumpTemp = temp; _dumpSlot = slot; _dumpPart = 0; _dumpImgLen = 0;
        if (a[2] == kAreaImage) {
            _dump = Dump::Image; _dumpLeft = 1;
        } else if (a[2] == kAreaCommon) {
            uint32_t nn = temp ? 1u : (sz[1] ? sz[1] : 1u);
            if (! temp && slot + nn > SlotStore::kSlots) nn = SlotStore::kSlots - slot;
            _dumpLeft = static_cast<uint8_t>(nn);
            _dump = (sz[3] == kSizeCommon) ? Dump::Commons : Dump::Programs;
        } else {
            _dump = Dump::None;
            return kNone;
        }
        return kReq;
    }
    if (body[4] != kCmdDt1) return kNone;

    uint8_t slot;
    if (a[0] == kATemp && a[1] == 0x00) slot = kTempSlot;
    else if (a[0] == kAPerf && a[1] < SlotStore::kSlots) slot = a[1];
    else return kNone;

    const uint8_t* d = body + 9;
    const size_t   len = n - 10;
    switch (a[2]) {
        case kAreaImage: return areaImage(slot, a[3], d, len);
        case kAreaStore:
            if (slot == kTempSlot || a[3] != 0 || len < 1 || d[0] != 1) return kBad;
            if (len >= 1 + JpMap::kNameLen) {          // a name came with it
                char name[JpMap::kNameLen + 1];
                size_t k = JpMap::kNameLen;
                for (size_t i = 0; i < JpMap::kNameLen; ++i) {
                    const uint8_t c = d[1 + i];
                    name[i] = (c < 32 || c > 125) ? ' ' : static_cast<char>(c);
                }
                while (k > 0 && name[k - 1] == ' ') --k;   // trailing spaces off
                name[k] = '\0';
                if (k > 0) _host.setLiveName(name);       // all blank: keep the name
            }
            return storeLive(slot);
        case kAreaCommon: case kAreaPartUp: case kAreaPartLo:
        case kAreaUpper: case kAreaUpper + 1: case kAreaLower: case kAreaLower + 1:
        case kAreaPerf:
            return areaJp(slot, a[2], a[3], d, len, nowMs);
        default:
            return kNone;                  // (08 ..: the JP's areas we do not have)
    }
}

JT_COLD bool JtXfer::startJp(uint8_t slot, uint32_t nowMs)
{
    _jp.slot = slot;
    _jp.lastMs = nowMs;
    if (slot == kTempSlot) {
        if (_tempValid) _jp.prog = _temp; else JpMap::initProgram(_jp.prog);
    } else {
        programOf(slot, _jp.prog);
    }
    return true;
}

JT_COLD uint32_t JtXfer::areaJp(uint8_t slot, uint8_t area, uint8_t off,
                                const uint8_t* d, size_t len, uint32_t nowMs)
{
    uint32_t r = 0;
    if (_jp.slot != slot) {
        r |= commitJp();                   // another slot's write was in progress
        startJp(slot, nowMs);
    }
    JpMap::Program& p = _jp.prog;
    for (size_t i = 0; i < len; ++i) {
        const size_t  at = static_cast<size_t>(off) + i;
        const uint8_t v  = d[i];
        switch (area) {
            case kAreaCommon:
                if (at < JpMap::kNameLen) p.upper[at] = (v < 32 || v > 125) ? 32 : v;
                else if (at == 0x10) p.perf[JpMap::kPfMode] = v > JpMap::kSplit ? static_cast<uint8_t>(JpMap::kSingle) : v;
                else if (at == 0x11) p.perf[JpMap::kPfSplit] = v;
                else if (at == 0x13) p.perf[JpMap::kPfBalance] = v;
                break;
            case kAreaPartUp: case kAreaPartLo: {   // DELAY 4, LFO1 5, CHORUS 6 SYNC
                const uint8_t part = (area == kAreaPartLo) ? 1 : 0;
                if (at == 4) p.perf[JpMap::kPfDelaySyncUpper + part] = v;
                else if (at == 5) p.perf[JpMap::kPfLfo1SyncUpper + part] = v;
                else if (at == 6) p.perf[JpMap::kPfChorusSyncUpper + part] = v;
                break;
            }
            case kAreaUpper: case kAreaUpper + 1: case kAreaLower: case kAreaLower + 1: {
                const size_t b = ((area & 1u) ? 128u : 0u) + at;
                if (b < JpMap::kPatchBytes)
                    (area < kAreaLower ? p.upper : p.lower)[b] = v;
                break;
            }
            case kAreaPerf:
                if (at < JpMap::kPerfBytes) p.perf[at] = v;
                break;
            default: break;
        }
    }
    _jp.lastMs = nowMs;
    r |= (slot == kTempSlot) ? kTemp : kSlot;
    if (area == kAreaPerf) r |= commitJp();    // M-vance's last area: take it now
    return r;
}

JT_COLD size_t JtXfer::build(const JpMap::Program& p, uint8_t* out, size_t cap)
{
    ParameterStore& s = _host.scratch();
    s.resetToDefaults(Origin::SysEx);
    const Performance::Setup su = JpMap::applyProgram(s, p, _host.channelA(), Origin::SysEx);
    char name[JpMap::kNameLen + 1];
    JpMap::programName(p, name);
    return Performance::save(s, name, 0, su, out, cap);
}

JT_COLD uint32_t JtXfer::commitJp()
{
    if (_jp.slot == kNoSlot) return 0;
    const uint8_t slot = _jp.slot;
    _jp.slot = kNoSlot;
    JpMap::sanitise(_jp.prog);

    if (slot == kTempSlot) {
        _temp = _jp.prog;
        _tempValid = true;
        const Performance::Setup su =
            JpMap::applyProgram(_host.live(), _temp, _host.channelA(), Origin::SysEx);
        _host.applySetup(su);
        return kTemp;
    }
    const size_t len = build(_jp.prog, _work, sizeof _work);
    if (len == 0 || ! _slots.put(slot, _work, len, &_jp.prog)) return kBad;
    _lastSlot = slot;
    return kSlot | kStored;
}

JT_COLD uint32_t JtXfer::areaImage(uint8_t slot, uint8_t chunk, const uint8_t* d, size_t len)
{
    uint8_t raw[kChunk];
    const size_t m = unpack7(d, len, raw, sizeof raw);
    if (m == 0 || chunk >= 128) return kBad;
    if (_img.slot != slot || chunk == 0) {       // a new image starts with chunk 0
        _img.slot = slot;
        memset(_img.seen, 0, sizeof _img.seen);
    }
    const size_t at = static_cast<size_t>(chunk) * kChunk;
    if (at + m > sizeof _img.buf) { _img.slot = kNoSlot; return kBad; }
    memcpy(_img.buf + at, raw, m);
    _img.seen[chunk >> 3] = static_cast<uint8_t>(_img.seen[chunk >> 3] | (1u << (chunk & 7u)));

    const uint32_t r = (slot == kTempSlot) ? kTemp : kSlot;
    if (! (_img.seen[0] & 1u)) return r;          // the header is in chunk 0
    const size_t total = Performance::kHeaderSize + get32(_img.buf + 32) +
                         get32(_img.buf + 36) + Performance::kCrcSize;
    if (total > sizeof _img.buf) { _img.slot = kNoSlot; return kBad; }
    const size_t chunks = (total + kChunk - 1) / kChunk;
    for (size_t c = 0; c < chunks; ++c)
        if (! (_img.seen[c >> 3] & (1u << (c & 7u)))) return r;   // not all here yet

    _img.slot = kNoSlot;
    if (slot == kTempSlot) {
        const Performance::LoadResult lr =
            Performance::load(_img.buf, total, _host.live(), Origin::SysEx);
        if (lr.status != Performance::Status::Ok) return kBad;
        _host.applySetup(lr.info.setup);
        _tempValid = false;                        // what plays is no JP program now
        return kTemp;
    }
    if (! _slots.put(slot, _img.buf, total, nullptr)) return kBad;
    _lastSlot = slot;
    return kSlot | kStored;
}

JT_COLD uint32_t JtXfer::storeLive(uint8_t slot)
{
    const size_t len = Performance::save(_host.live(), _host.liveName(), 0,
                                         _host.liveSetup(), _work, sizeof _work);
    if (len == 0 || ! _slots.put(slot, _work, len, nullptr)) return kBad;
    _lastSlot = slot;
    return kSlot | kStored;
}

JT_COLD uint32_t JtXfer::tick(uint32_t nowMs)
{
    if (_jp.slot != kNoSlot && static_cast<uint32_t>(nowMs - _jp.lastMs) >= kJpQuietMs)
        return commitJp();
    return 0;
}

// -----------------------------------------------------------------------------
// Answer
// -----------------------------------------------------------------------------

JT_COLD void JtXfer::programOf(uint8_t slot, JpMap::Program& out)
{
    if (slot == kTempSlot) {                       // what plays
        if (_tempValid) out = _temp;               // the last JP audition, as sent
        else JpMap::exportProgram(_host.live(), _host.liveSetup(), _host.liveName(), out);
        return;
    }
    if (_slots.shadow(slot, out)) return;
    const SlotStore::Entry& e = _slots.entry(slot);
    if (! e.used && _host.factory(slot, out)) return;

    // No shadow (stored from the panel, or written as a JT image): the nearest
    // JP program, exported from the slot's performance (JpMap, Phase 1b).
    JpMap::initProgram(out);
    if (! e.used) return;
    const size_t n = _slots.image(slot, _work, sizeof _work);
    if (n == 0) return;
    ParameterStore& s = _host.scratch();
    s.resetToDefaults(Origin::SysEx);
    const Performance::LoadResult lr = Performance::load(_work, n, s, Origin::SysEx);
    if (lr.status != Performance::Status::Ok) return;
    JpMap::exportProgram(s, lr.info.setup, e.name, out);
}

JT_COLD size_t JtXfer::imageOf(uint8_t slot, uint8_t* out, size_t cap)
{
    if (slot == kTempSlot)
        return Performance::save(_host.live(), _host.liveName(), 0, _host.liveSetup(), out, cap);
    const size_t n = _slots.image(slot, out, cap);
    if (n) return n;
    JpMap::Program p;
    if (! _host.factory(slot, p)) JpMap::initProgram(p);
    return build(p, out, cap);
}

JT_COLD size_t JtXfer::next(uint8_t* out, size_t cap)
{
    if (out == nullptr || cap < kMsgMax) return 0;

    if (_identDue) {
        _identDue = false;
        const uint8_t r[kIdentLen] = { 0xF0, 0x7E, kDev, 0x06, 0x02, 0x7D, 'J', 'T', '8', '0',
                                       _ver[0], _ver[1], _ver[2], 0x00, 0xF7 };
        memcpy(out, r, kIdentLen);
        return kIdentLen;
    }
    if (_dump == Dump::None || _dumpLeft == 0) { _dump = Dump::None; return 0; }

    const uint8_t slot = _dumpTemp ? kTempSlot : _dumpSlot;
    const uint8_t a3   = _dumpTemp ? kATemp : kAPerf;
    const uint8_t a2   = _dumpTemp ? 0x00 : _dumpSlot;
    size_t len = 0;

    if (_dump == Dump::Image) {
        if (_dumpPart == 0) _dumpImgLen = imageOf(slot, _dumpImg, sizeof _dumpImg);
        const size_t at = static_cast<size_t>(_dumpPart) * kChunk;
        if (_dumpImgLen == 0 || at >= _dumpImgLen) { _dump = Dump::None; return 0; }
        const size_t m = (_dumpImgLen - at < kChunk) ? _dumpImgLen - at : kChunk;
        uint8_t packed[kChunk + (kChunk + 6) / 7];
        const size_t pl = pack7(_dumpImg + at, m, packed);
        len = dt1(out, a3, a2, kAreaImage, _dumpPart, packed, pl);
        ++_dumpPart;
        if (at + m >= _dumpImgLen) _dump = Dump::None;
        return len;
    }

    // Programs / Commons
    if (_dumpPart == 0) programOf(slot, _dumpProg);
    switch (_dumpPart) {
        case 0: {
            uint8_t com[JpMap::kCommonBytes];
            memcpy(com, _dumpProg.upper, JpMap::kNameLen);
            com[16] = _dumpProg.perf[JpMap::kPfMode];
            com[17] = _dumpProg.perf[JpMap::kPfSplit];
            com[18] = 0;                                       // PANEL SELECT: UPPER
            com[19] = _dumpProg.perf[JpMap::kPfBalance];
            len = dt1(out, a3, a2, kAreaCommon, 0, com, sizeof com);
            break;
        }
        case 1: len = dt1(out, a3, a2, kAreaUpper, 0, _dumpProg.upper, JpMap::kPatchBytes); break;
        case 2: len = dt1(out, a3, a2, kAreaLower, 0, _dumpProg.lower, JpMap::kPatchBytes); break;
        default: len = dt1(out, a3, a2, kAreaPerf, 0, _dumpProg.perf, JpMap::kPerfBytes); break;
    }
    const uint8_t parts = (_dump == Dump::Commons) ? 1 : 4;
    if (++_dumpPart >= parts) {
        _dumpPart = 0;
        ++_dumpSlot;
        if (--_dumpLeft == 0) _dump = Dump::None;
    }
    return len;
}

} // namespace JT
