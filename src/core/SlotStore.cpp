// =============================================================================
// SlotStore.cpp — the JT-8000's 64 performance slots (see SlotStore.h)
// =============================================================================
// (c) 2026 Kris Bishop — MIT licensed.
// =============================================================================
#include "core/SlotStore.h"

#include <string.h>

#include "core/AudioConfig.h"   // JT_COLD
#include "core/dsp/Crc32.h"

namespace JT {

namespace {

const uint8_t kMagic[4] = { 'J', 'T', 'S', '1' };
constexpr uint8_t kVersion    = 1;
constexpr uint8_t kFlagShadow = 0x01u;

void put32(uint8_t* p, uint32_t v)
{
    p[0] = static_cast<uint8_t>(v);       p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16); p[3] = static_cast<uint8_t>(v >> 24);
}
uint32_t get32(const uint8_t* p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// A full check of a JTF1 image without a store: header and layer lengths
// (peekInfo, layerImage), then the outer CRC over everything before it
// (Performance.h: "CRC-32 over every byte before this field").
JT_COLD bool imageOk(const uint8_t* image, size_t len, Performance::Info& info)
{
    if (image == nullptr) return false;
    if (len < Performance::kHeaderSize + Performance::kCrcSize) return false;
    if (len > Performance::kMaxEncodedSize) return false;
    if (! Performance::peekInfo(image, len, info)) return false;
    const uint8_t* a = nullptr; const uint8_t* b = nullptr;
    size_t la = 0, lb = 0;
    if (! Performance::layerImage(image, len, 0, a, la) ||
        ! Performance::layerImage(image, len, 1, b, lb)) return false;
    const size_t body = len - Performance::kCrcSize;
    return Crc32::compute(image, body) == get32(image + body);
}

} // namespace

JT_COLD SlotStore::SlotStore(SlotMedia& media, uint8_t* pending, size_t pendingRecords)
    : _media(media), _pending(pending), _pendingRecords(pendingRecords)
{
    if (_pendingRecords > kSlots) _pendingRecords = kSlots;
    for (uint8_t s = 0; s < kSlots; ++s) {
        _poolOf[s] = kNone;
        _pendingLen[s] = 0;
        _entries[s] = Entry{};
        _entries[s].name[0] = '\0';
    }
}

JT_COLD size_t SlotStore::encode(const uint8_t* image, size_t len,
                                 const JpMap::Program* shadow, uint8_t* out, size_t cap)
{
    const size_t total = kHeader + len + (shadow ? kShadowBytes : 0);
    if (image == nullptr || out == nullptr || total > cap) return 0;
    memcpy(out, kMagic, 4);
    out[4] = kVersion;
    out[5] = shadow ? kFlagShadow : 0u;
    out[6] = 0; out[7] = 0;
    put32(out + 8, static_cast<uint32_t>(len));
    memcpy(out + kHeader, image, len);
    if (shadow) {
        uint8_t* q = out + kHeader + len;
        memcpy(q, shadow->upper, JpMap::kPatchBytes);
        memcpy(q + JpMap::kPatchBytes, shadow->lower, JpMap::kPatchBytes);
        memcpy(q + 2 * JpMap::kPatchBytes, shadow->perf, JpMap::kPerfBytes);
    }
    put32(out + 12, Crc32::compute(out + kHeader, total - kHeader));
    return total;
}

JT_COLD bool SlotStore::decode(const uint8_t* rec, size_t len,
                               const uint8_t*& image, size_t& imageLen,
                               const uint8_t*& shadow)
{
    if (rec == nullptr || len < kHeader || memcmp(rec, kMagic, 4) != 0) return false;
    if (rec[4] != kVersion) return false;
    const size_t il = get32(rec + 8);
    const bool   hasShadow = (rec[5] & kFlagShadow) != 0;
    if (kHeader + il + (hasShadow ? kShadowBytes : 0) != len) return false;
    if (Crc32::compute(rec + kHeader, len - kHeader) != get32(rec + 12)) return false;
    image    = rec + kHeader;
    imageLen = il;
    shadow   = hasShadow ? rec + kHeader + il : nullptr;
    return true;
}

JT_COLD void SlotStore::fillEntry(uint8_t slot, const uint8_t* rec, size_t len)
{
    Entry& e = _entries[slot];
    e = Entry{};
    e.name[0] = '\0';
    const uint8_t* img = nullptr; const uint8_t* sh = nullptr; size_t il = 0;
    Performance::Info info{};
    if (len == 0 || ! decode(rec, len, img, il, sh) || ! imageOk(img, il, info)) return;
    memcpy(e.name, info.name, sizeof e.name);
    e.name[Performance::kNameLen] = '\0';
    for (size_t n = strlen(e.name); n > 0 && e.name[n - 1] == ' '; --n)
        e.name[n - 1] = '\0';                     // the codec pads; the browser trims
    e.perfMode  = info.setup.perfMode;
    e.used      = true;
    e.hasShadow = sh != nullptr;
}

JT_COLD void SlotStore::begin()
{
    for (uint8_t s = 0; s < kSlots; ++s) {
        const uint8_t* rec = nullptr;
        fillEntry(s, rec, record(s, rec));
    }
}

const SlotStore::Entry& SlotStore::entry(uint8_t slot) const
{
    return _entries[slot < kSlots ? slot : 0];
}

JT_COLD size_t SlotStore::record(uint8_t slot, const uint8_t*& rec)
{
    rec = nullptr;
    if (slot >= kSlots) return 0;
    if (_poolOf[slot] != kNone) {
        rec = _pending + static_cast<size_t>(_poolOf[slot]) * kMaxRecord;
        return _pendingLen[slot];
    }
    const size_t n = _media.read(slot, _scratch, sizeof _scratch);
    if (n == 0 || n > sizeof _scratch) return 0;
    rec = _scratch;
    return n;
}

JT_COLD bool SlotStore::put(uint8_t slot, const uint8_t* image, size_t len,
                            const JpMap::Program* shadow)
{
    Performance::Info info{};
    if (slot >= kSlots || ! imageOk(image, len, info)) return false;

    uint8_t idx = _poolOf[slot];
    if (idx == kNone) {
        if (_pendingCount >= _pendingRecords || _pending == nullptr) return false;
        // the lowest free pool record
        bool taken[kSlots] = {};
        for (uint8_t s = 0; s < kSlots; ++s)
            if (_poolOf[s] != kNone) taken[_poolOf[s]] = true;
        idx = 0;
        while (taken[idx]) ++idx;
    }
    uint8_t* rec = _pending + static_cast<size_t>(idx) * kMaxRecord;
    const size_t n = encode(image, len, shadow, rec, kMaxRecord);
    if (n == 0) return false;
    if (_poolOf[slot] == kNone) { _poolOf[slot] = idx; ++_pendingCount; }
    _pendingLen[slot] = static_cast<uint16_t>(n);
    fillEntry(slot, rec, n);
    return true;
}

JT_COLD size_t SlotStore::image(uint8_t slot, uint8_t* out, size_t cap)
{
    const uint8_t* rec = nullptr;
    const size_t n = record(slot, rec);
    const uint8_t* img = nullptr; const uint8_t* sh = nullptr; size_t il = 0;
    if (n == 0 || ! decode(rec, n, img, il, sh) || il > cap || out == nullptr) return 0;
    memcpy(out, img, il);
    return il;
}

JT_COLD bool SlotStore::shadow(uint8_t slot, JpMap::Program& out)
{
    const uint8_t* rec = nullptr;
    const size_t n = record(slot, rec);
    const uint8_t* img = nullptr; const uint8_t* sh = nullptr; size_t il = 0;
    if (n == 0 || ! decode(rec, n, img, il, sh) || sh == nullptr) return false;
    memcpy(out.upper, sh, JpMap::kPatchBytes);
    memcpy(out.lower, sh + JpMap::kPatchBytes, JpMap::kPatchBytes);
    memcpy(out.perf, sh + 2 * JpMap::kPatchBytes, JpMap::kPerfBytes);
    return true;
}

JT_COLD bool SlotStore::flushOne()
{
    for (uint8_t s = 0; s < kSlots; ++s) {
        if (_poolOf[s] == kNone) continue;
        const uint8_t* rec = _pending + static_cast<size_t>(_poolOf[s]) * kMaxRecord;
        if (! _media.write(s, rec, _pendingLen[s])) return false;   // stays pending
        _poolOf[s] = kNone;
        _pendingLen[s] = 0;
        --_pendingCount;
        return true;
    }
    return false;
}

JT_COLD size_t SlotStore::flush()
{
    size_t written = 0;
    for (uint8_t s = 0; s < kSlots; ++s) {
        if (_poolOf[s] == kNone) continue;
        const uint8_t* rec = _pending + static_cast<size_t>(_poolOf[s]) * kMaxRecord;
        if (! _media.write(s, rec, _pendingLen[s])) continue;   // stays pending
        _poolOf[s] = kNone;
        _pendingLen[s] = 0;
        --_pendingCount;
        ++written;
    }
    return written;
}

} // namespace JT
