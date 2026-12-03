// =============================================================================
// SlotMediaLfs.cpp — the 64 performance slots on the Teensy's own flash
// =============================================================================
// See SlotMediaLfs.h.
//
// © 2026 Kris Bishop — MIT licensed.
// =============================================================================
#include "platform/SlotMediaLfs.h"

#include "core/AudioConfig.h"   // JT_COLD

namespace JT {

JT_COLD void SlotMediaLfs::pathOf(uint8_t slot, bool tmp, char* out)
{
    // "/slotNN.jts" — 11 characters + NUL
    out[0] = '/'; out[1] = 's'; out[2] = 'l'; out[3] = 'o'; out[4] = 't';
    out[5] = static_cast<char>('0' + (slot / 10u) % 10u);
    out[6] = static_cast<char>('0' + slot % 10u);
    out[7] = '.';
    out[8] = tmp ? 't' : 'j';
    out[9] = tmp ? 'm' : 't';
    out[10] = tmp ? 'p' : 's';
    out[11] = '\0';
}

JT_COLD bool SlotMediaLfs::begin()
{
    _ok = _fs.begin(kBytes);
    return _ok;
}

JT_COLD size_t SlotMediaLfs::read(uint8_t slot, uint8_t* buf, size_t cap)
{
    if (! _ok || buf == nullptr) return 0;
    char path[12];
    pathOf(slot, false, path);
    if (! _fs.exists(path)) return 0;
    File f = _fs.open(path, FILE_READ);
    if (! f) return 0;
    const size_t len = static_cast<size_t>(f.size());
    size_t got = 0;
    if (len <= cap) got = static_cast<size_t>(f.read(buf, len));
    f.close();
    return got == len ? len : 0;
}

JT_COLD bool SlotMediaLfs::write(uint8_t slot, const uint8_t* data, size_t len)
{
    if (! _ok || data == nullptr) return false;
    char path[12], tmp[12];
    pathOf(slot, false, path);
    pathOf(slot, true, tmp);
    if (_fs.exists(tmp)) _fs.remove(tmp);
    File f = _fs.open(tmp, FILE_WRITE_BEGIN);
    if (! f) return false;
    const size_t put = static_cast<size_t>(f.write(data, len));
    f.close();
    if (put != len) { _fs.remove(tmp); return false; }
    return _fs.rename(tmp, path);              // replaces the old record whole
}

JT_COLD uint32_t SlotMediaLfs::usedBytes()  { return _ok ? static_cast<uint32_t>(_fs.usedSize())  : 0u; }
JT_COLD uint32_t SlotMediaLfs::totalBytes() { return _ok ? static_cast<uint32_t>(_fs.totalSize()) : 0u; }

} // namespace JT
