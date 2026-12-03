// =============================================================================
// SlotMediaLfs.h — the 64 performance slots on the Teensy's own flash
// =============================================================================
// Patch-store Phase 2 (Kris 30 Nov 2026): the SlotMedia that PatchBank /
// SlotStore write through.  LittleFS_Program keeps a filesystem in the top
// kBytes of the Teensy 4.1's program flash (the firmware is ~1.2 MB of the
// 7.9 MB), so no SD card is needed.  One file a slot ("/slotNN.jts"), each
// written as a temporary file then renamed over the old one, so a power cut
// mid-write leaves the old record whole (littlefs renames atomically).
//
// TIMING: erasing / programming program flash stalls everything fetched from
// flash, code and tables alike.  This class does not police that; PatchBank
// writes only while nothing sounds (tick()).
//
// The filesystem survives firmware uploads as long as the firmware stays
// below it: the Teensy loader erases only what the new program occupies.
//
// © 2026 Kris Bishop — MIT licensed.
// =============================================================================
#pragma once

#include <LittleFS.h>

#include "core/SlotStore.h"

namespace JT {

class SlotMediaLfs : public SlotMedia {
public:
    // Flash given to the slot filesystem.  64 records take ~264 KB; the rest
    // is littlefs' own overhead and room for wear levelling.
    static constexpr uint32_t kBytes = 1024u * 1024u;

    // Mount (formatting a blank region on first use).  False: no
    // filesystem; reads then find nothing and writes fail (stay pending).
    bool begin();
    bool ok() const { return _ok; }

    size_t read(uint8_t slot, uint8_t* buf, size_t cap) override;
    bool   write(uint8_t slot, const uint8_t* data, size_t len) override;

    uint32_t usedBytes();
    uint32_t totalBytes();

private:
    // "/slotNN.jts", or "/slotNN.tmp" for the temporary copy.
    static void pathOf(uint8_t slot, bool tmp, char* out);

    LittleFS_Program _fs;
    bool             _ok = false;
};

} // namespace JT
