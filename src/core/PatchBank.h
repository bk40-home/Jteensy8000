// =============================================================================
// PatchBank.h — the 64 performances, selected and edited over MIDI
// =============================================================================
// Patch-store proposal rev 2, Phase 2 (Kris 30 Nov 2026,
// juce-ui/patch-store-proposal-2026-11-27.md).  Everything the firmware needs
// that is NOT hardware: the slots (SlotStore), the editors' wire (JtXfer), and
// what selecting, storing and auditioning DO to the live parameter store.
// The platform supplies the media (LittleFS), moves SysEx bytes in and out of
// its ports, and says when nothing sounds.  Host-tested
// (test/test_patch_bank.cpp); the plugin's embedded engine can use the same
// class (Phase 3, R6a).
//
// SELECT (Program Change 0..63, R4a, or select()):
//   stored slot  -> its JTF1 into the live store (one bulk), its setup
//   empty slot   -> the factory program (R7a: M-vance's bank) through JpMap
//   kInitSlot    -> INIT: Patch + PatchShared back to the table defaults,
//                   SINGLE; the MIDI channels are kept
//   The live store's change is broadcast to the editors by the existing
//   ParamBroadcast path (Origin::PatchLoad), so the panels follow.
//
// STORE (JtXfer 03 pp 7F): what plays becomes slot pp and the current
//   program; the name comes with the message or stays.
//
// FLASH: written only by tick() while the caller says nothing sounds, one
//   record per call, kFlushQuietMs after the last slot change (proposal R3a;
//   program-flash erase stalls code and data fetched from flash).
//
// Control plane only (loop context).  Heap-free; ~28 KB of object (two JTF1
// buffers, a scratch store, the slot index), so the firmware puts it in
// DMAMEM.  The pending pool (kMaxRecord per slot) is the caller's: PSRAM.
//
// (c) 2026 Kris Bishop — MIT licensed.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "core/JpMap.h"
#include "core/JtXfer.h"
#include "core/ParameterStore.h"
#include "core/Performance.h"
#include "core/SlotStore.h"

namespace JT {

class PatchBank : public XferHost {
public:
    static constexpr uint8_t  kNoSlot       = 0xFF;
    static constexpr uint8_t  kInitSlot     = SlotStore::kSlots - 1;   // slot 64: INIT
    static constexpr uint32_t kFlushQuietMs = 500;    // after the last slot change

    // 'live' is the synth's store.  'factory' holds up to kInitSlot programs
    // (slot n's factory program is factory[n]); nullptr / 0 for none.
    // 'version' ("a.b.c") is what the Device Inquiry reports.
    PatchBank(ParameterStore& live, SlotMedia& media,
              uint8_t* pending, size_t pendingRecords,
              const JpMap::Program* factory, size_t factoryCount,
              const char* version);

    // Read the slots from the media (boot).
    void begin() { _slots.begin(); }

    // --- MIDI in -------------------------------------------------------------
    // One whole SysEx message (F0 .. F7; either may be missing).  Returns
    // JtXfer's bits: kReq / kIdent mean replies are queued (send them back to
    // the port this came from).
    uint32_t onSysEx(const uint8_t* msg, size_t n, uint32_t nowMs);

    // Program Change.  Taken when 'channel' (1..16) is layer A's or layer
    // B's channel and 'program' < 64.  True when a program was selected (the
    // caller then releases held notes and tells the other ports).
    bool onProgramChange(uint8_t channel, uint8_t program);

    // Select a slot outright (0..63).  False for a bad slot or a stored slot
    // that fails its checks (nothing then changes).
    bool select(uint8_t slot);

    // --- MIDI out ------------------------------------------------------------
    // The next queued reply (F0 .. F7) into 'out' (>= JtXfer::kMsgMax).
    size_t nextOut(uint8_t* out, size_t cap) { return _xfer.next(out, cap); }

    // --- housekeeping --------------------------------------------------------
    // Every loop pass: a JP write that never got its 70 area is taken; while
    // 'silent', one pending record goes to the media.  True when one did.
    bool tick(uint32_t nowMs, bool silent);

    // --- state ---------------------------------------------------------------
    uint8_t     currentSlot() const { return _current; }    // kNoSlot before the first select
    const char* currentName() const { return _name; }
    const SlotStore& slots() const { return _slots; }
    SlotStore&  slots() { return _slots; }

    // perf.* in the store <-> a Performance::Setup (channels 1..16).
    static Performance::Setup setupOf(const ParameterStore& s);
    static void applySetupTo(ParameterStore& s, const Performance::Setup& su, Origin origin);

    // --- XferHost ------------------------------------------------------------
    ParameterStore&    live() override { return _live; }
    ParameterStore&    scratch() override { return _scratch; }
    Performance::Setup liveSetup() override { return setupOf(_live); }
    void               applySetup(const Performance::Setup& su) override
                       { applySetupTo(_live, su, Origin::SysEx); }
    const char*        liveName() override { return _name; }
    void               setLiveName(const char* name) override;
    uint8_t            channelA() override { return setupOf(_live).midiChannelA; }
    bool               factory(uint8_t slot, JpMap::Program& out) override;

private:
    void setName(const char* name);

    ParameterStore&       _live;
    const JpMap::Program* _factory;
    size_t                _factoryCount;
    SlotStore             _slots;
    ParameterStore        _scratch;
    JtXfer                _xfer;
    uint8_t               _img[Performance::kMaxEncodedSize];   // select's image
    uint8_t               _current = kNoSlot;
    char                  _name[Performance::kNameLen + 1] = "INIT";
    uint32_t              _lastChangeMs = 0;
};

} // namespace JT
