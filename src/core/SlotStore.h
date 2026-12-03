// =============================================================================
// SlotStore.h — the JT-8000's 64 performance slots
// =============================================================================
// Patch-store proposal rev 2 (Kris 27 Nov 2026, juce-ui/patch-store-proposal-
// 2026-11-27.md): the Teensy holds 64 performances and is the master; the
// editors (web UI / plugin, ESP32) read from it.
//
// A slot holds ONE record:
//   * the performance as a JTF1 image (Performance.h): both layers, every
//     parameter at full float resolution, the setup (mode, split, ...);
//   * optionally the "JP shadow": the JP-8080 program the slot was written
//     from (JpMap::Program, 512 bytes).  The JP -> JT mapping cannot be
//     reversed exactly, so a JP read of the slot answers with these original
//     bytes and reads back exactly what was sent.  A store from the panel
//     (a JT performance) drops it.
//
// Storage is behind SlotMedia (LittleFS on the Teensy's program flash, a file
// in the plugin, RAM in the tests).  Writes are held in RAM ("pending") and
// reach the media only when the caller calls flush(): on the Teensy only
// while nothing sounds, because erasing program flash stalls the code that
// runs from it (M-vance's rule, mv_prog.h).  The pending space is the
// caller's (PSRAM on the Teensy), one record per slot it should hold.
//
// Record layout (little-endian, frozen; a change needs a new magic):
//   0  4  magic "JTS1"
//   4  1  version (1)
//   5  1  flags: bit 0 = a JP shadow follows the image
//   6  2  reserved (0)
//   8  4  image length (bytes of the JTF1 image)
//   12 4  CRC-32 of bytes 16 .. end
//   16 .. the JTF1 image, then the shadow (upper 248, lower 248, perf 16)
//
// Control plane only.  Heap-free.  Host-tested (test/test_slot_store.cpp).
//
// (c) 2026 Kris Bishop — MIT licensed.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "core/JpMap.h"
#include "core/Performance.h"

namespace JT {

// Where slot records live.  read() returns the record's length, 0 when the
// slot is empty or cannot be read; write() replaces the record whole.
class SlotMedia {
public:
    virtual ~SlotMedia() = default;
    virtual size_t read(uint8_t slot, uint8_t* buf, size_t cap) = 0;
    virtual bool   write(uint8_t slot, const uint8_t* data, size_t len) = 0;
};

class SlotStore {
public:
    static constexpr uint8_t kSlots       = 64;
    static constexpr size_t  kHeader      = 16;
    static constexpr size_t  kShadowBytes = 2 * JpMap::kPatchBytes + JpMap::kPerfBytes;
    static constexpr size_t  kMaxRecord   =
        kHeader + Performance::kMaxEncodedSize + kShadowBytes;

    // What the browser shows for a slot, kept in RAM for all 64 (no media
    // read to list names).
    struct Entry {
        char    name[Performance::kNameLen + 1];
        uint8_t perfMode;     // 0 Single, 1 Layer, 2 Split
        bool    used;         // false: nothing stored (the caller's factory)
        bool    hasShadow;
    };

    // 'pending' holds up to 'pendingRecords' records of kMaxRecord bytes.
    SlotStore(SlotMedia& media, uint8_t* pending, size_t pendingRecords);

    // Read every slot's record once (boot) to fill the entries.  A record
    // that fails its CRC or its JTF1 check counts as empty.
    void begin();

    const Entry& entry(uint8_t slot) const;

    // Store a performance: 'image' a JTF1 image (checked here), 'shadow' the
    // JP program it came from, or nullptr.  In RAM at once (reads see it);
    // on the media after flush().  False: bad slot, bad image, or no pending
    // space left (flush first).
    bool put(uint8_t slot, const uint8_t* image, size_t len,
             const JpMap::Program* shadow);

    // The slot's JTF1 image into 'out': its length, 0 when empty.
    size_t image(uint8_t slot, uint8_t* out, size_t cap);

    // The slot's JP shadow: false when it has none.
    bool shadow(uint8_t slot, JpMap::Program& out);

    // Records waiting for the media.
    bool   dirty() const { return _pendingCount > 0; }
    size_t pendingCount() const { return _pendingCount; }

    // Write every pending record to the media (lowest slot number first);
    // returns how many were written.  A failed write stays pending.
    size_t flush();

    // Write ONE pending record (the lowest slot number): true if one was
    // written.  The firmware calls this once per loop pass while silent, so
    // a 64-slot bank send never holds the loop for more than one record's
    // erase + program.
    bool flushOne();

    // Build a record (exposed for the plugin's bank file and the tests).
    static size_t encode(const uint8_t* image, size_t len,
                         const JpMap::Program* shadow, uint8_t* out, size_t cap);
    // Check a record; on success point at its image and (optional) shadow.
    static bool decode(const uint8_t* rec, size_t len,
                       const uint8_t*& image, size_t& imageLen,
                       const uint8_t*& shadow);

private:
    // The record for a slot: pending, or read from the media into _scratch.
    // Returns its length (0: empty) and points 'rec' at it.
    size_t record(uint8_t slot, const uint8_t*& rec);
    void   fillEntry(uint8_t slot, const uint8_t* rec, size_t len);

    static constexpr uint8_t kNone = 0xFF;

    SlotMedia& _media;
    uint8_t*   _pending;
    size_t     _pendingRecords;
    size_t     _pendingCount = 0;
    uint8_t    _poolOf[kSlots];           // slot -> pending record index, kNone
    uint16_t   _pendingLen[kSlots];       // its length
    Entry      _entries[kSlots];
    uint8_t    _scratch[kMaxRecord];      // one record read from the media
};

} // namespace JT
