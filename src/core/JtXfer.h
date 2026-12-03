// =============================================================================
// JtXfer.h — performance transfer: the editors' wire to the 64 slots
// =============================================================================
// Patch-store proposal rev 2, R1a (Kris 27 Nov 2026): the JT-8000 speaks
// M-vance's transfer protocol UNCHANGED (M-vance/firmware/src/mv_xfer.h:
// JP-8080 SysEx), so the fm1-kit library page, M-vance's bank files
// (tools/make_bank.py) and every JP-8000 .syx work against it, plus ONE area
// of its own for everything "outwith the standard".
//
// In (DT1, F0 41 dev 00 06 12 a3 a2 a1 a0 data.. sum F7; any device id):
//   03 pp aa ..  PERFORMANCE pp (0..63) = slot pp+1
//   01 00 aa ..  the temporary performance: what plays now (audition)
//     aa 00        common: name 0..15, KEY MODE 0x10, SPLIT 0x11, BALANCE 0x13
//        40 / 41   UPPER patch (41: its bytes 128..247), 42 / 43 LOWER
//        70        M-vance's 16 performance bytes (JpMap::PerfByte)
//                  JP areas are gathered per slot and mapped (JpMap) when 70
//                  arrives, when another slot's message arrives, or kJpQuietMs
//                  after the last one (a JP-8000 file has no 70).  The slot
//                  keeps the JP bytes as its shadow (SlotStore.h).
//        71 kk     THE JT AREA: chunk kk (0..127) of the slot's JTF1 image,
//                  kChunk bytes a chunk, 7-bit packed (8 -> 7: a byte of high
//                  bits, then up to 7 low-7 bytes).  The image is taken when
//                  every chunk of it has come and its CRC is good; the slot's
//                  shadow is dropped.  At 01 00: what plays becomes it.
//        7F 00     STORE WHAT PLAYS into slot pp (data: 01, then optionally
//                  16 name bytes: the name to store it under, ASCII 32..125;
//                  all spaces = keep the current name).
//                  The engine encodes its own state: nothing is re-encoded by
//                  an editor.
// Request (RQ1, F0 41 dev 00 06 11 a3 a2 a1 a0 s3 s2 s1 s0 sum F7):
//   03 pp 00 00 / 00 nn 00 00   slots pp .. pp+nn-1, 4 DT1s each (00 40 42 70),
//                               byte-identical to M-vance's dump (nn 0: one)
//   03 pp 00 00 / 00 nn 00 14   their common areas only (names: 32 bytes each)
//   03 pp 71 00                 slot pp's JTF1 image (its 71 chunks)
//   01 00 00 00 / 01 00 71 00   the same for what plays
// Who is there: the MIDI Universal Device Inquiry F0 7E dev 06 01 F7 (dev 7F
// or 10h) -> F0 7E 10 06 02 7D 'J' 'T' '8' '0' v1 v2 v3 00 F7.
//
// The JP answer for a slot with no shadow (stored from the panel, or written
// as a JT image) is the nearest JP program, exported from its performance
// (JpMap::exportProgram: lossy, the rules are in JpMap.cpp).
//
// No acknowledgement (DT1 has none): a sender paces ~30-35 ms a message and
// reads back, as M-vance's adapter does.  One request at a time: a new one
// replaces the one being answered.  Control plane only, heap-free.
//
// (c) 2026 Kris Bishop — MIT licensed.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "core/JpMap.h"
#include "core/ParameterStore.h"
#include "core/Performance.h"
#include "core/SlotStore.h"

namespace JT {

// What the transfer needs from the synth around it.
class XferHost {
public:
    virtual ~XferHost() = default;
    // What plays (audition writes it; STORE reads it).
    virtual ParameterStore& live() = 0;
    // A spare store to build performances in: never the live one.
    virtual ParameterStore& scratch() = 0;
    // perf.* is Scope::Performance: the host owns it.
    virtual Performance::Setup liveSetup() = 0;
    virtual void applySetup(const Performance::Setup& setup) = 0;
    // The name STORE gives what plays.
    virtual const char* liveName() = 0;
    // A STORE that carried a name: what plays is called that from now on.
    virtual void setLiveName(const char* name) { (void)name; }
    // The user's layer-A channel (JpMap::applyProgram's channelA).
    virtual uint8_t channelA() = 0;
    // The factory program of a slot nothing was stored in (R7a); false: none.
    virtual bool factory(uint8_t slot, JpMap::Program& out) { (void)slot; (void)out; return false; }
};

class JtXfer {
public:
    // What a received message did (bits).
    enum : uint32_t {
        kNone = 0, kSlot = 1, kTemp = 2, kReq = 4, kBad = 8, kIdent = 16, kStored = 32
    };

    static constexpr uint8_t  kDev       = 0x10;   // device id a reply goes out with
    static constexpr size_t   kChunk     = 64;     // JTF1 bytes per area-71 message
    static constexpr size_t   kMsgMax    = 12 + JpMap::kPatchBytes;   // the longest message
    static constexpr size_t   kIdentLen  = 15;
    static constexpr uint32_t kJpQuietMs = 300;    // a JP write with no 70 is taken after this

    JtXfer(SlotStore& slots, XferHost& host, const char* version);

    // One received SysEx: 'body' is the bytes between F0 and F7.
    uint32_t rx(const uint8_t* body, size_t n, uint32_t nowMs);

    // Call every loop: takes a JP write that never got its 70 area.
    uint32_t tick(uint32_t nowMs);

    // The next message to send (F0 .. F7) into 'out' (>= kMsgMax): its
    // length, 0 when nothing is due.
    size_t next(uint8_t* out, size_t cap);

    uint8_t lastSlot() const { return _lastSlot; }   // 0xFF: none yet

    // --- helpers (public for the tests and the plugin) ----------------------
    static size_t packedSize(size_t raw) { return raw + (raw + 6) / 7; }
    static size_t pack7(const uint8_t* in, size_t n, uint8_t* out);
    static size_t unpack7(const uint8_t* in, size_t n, uint8_t* out, size_t cap);
    // A DT1 to a3 a2 a1 a0 carrying 'len' data bytes (each & 7F): its length.
    static size_t dt1(uint8_t* out, uint8_t a3, uint8_t a2, uint8_t a1, uint8_t a0,
                      const uint8_t* d, size_t len);
    // An RQ1 (for the tests and editors written in C++).
    static size_t rq1(uint8_t* out, uint8_t a3, uint8_t a2, uint8_t a1, uint8_t a0,
                      uint8_t s3, uint8_t s2, uint8_t s1, uint8_t s0);

private:
    static constexpr uint8_t kTempSlot = 0xFE;    // "slot" id of what plays
    static constexpr uint8_t kNoSlot   = 0xFF;

    // A JP write being gathered (one slot, or what plays).
    struct JpPending {
        uint8_t        slot = kNoSlot;
        uint32_t       lastMs = 0;
        JpMap::Program prog;
    };
    // A JTF1 image being gathered from area-71 chunks.
    struct ImgPending {
        uint8_t  slot = kNoSlot;
        uint8_t  seen[16] = {};      // chunk bitmap (128 chunks)
        uint8_t  buf[Performance::kMaxEncodedSize];
    };
    enum class Dump : uint8_t { None, Programs, Commons, Image };

    uint32_t areaJp(uint8_t slot, uint8_t area, uint8_t off,
                    const uint8_t* d, size_t len, uint32_t nowMs);
    uint32_t areaImage(uint8_t slot, uint8_t chunk, const uint8_t* d, size_t len);
    uint32_t storeLive(uint8_t slot);
    uint32_t commitJp();
    bool     startJp(uint8_t slot, uint32_t nowMs);
    // The JP program a slot answers with (shadow, factory, or interim INIT).
    void     programOf(uint8_t slot, JpMap::Program& out);
    // A slot's JTF1 image (stored, or built from its factory program).
    size_t   imageOf(uint8_t slot, uint8_t* out, size_t cap);
    // Build a JTF1 image from a JP program (scratch store).
    size_t   build(const JpMap::Program& p, uint8_t* out, size_t cap);

    SlotStore&  _slots;
    XferHost&   _host;
    uint8_t     _ver[3] = {0, 0, 0};

    JpPending   _jp;
    bool        _tempValid = false;          // _temp holds the last JP audition
    JpMap::Program _temp;
    ImgPending  _img;

    bool        _identDue = false;
    Dump        _dump = Dump::None;
    uint8_t     _dumpSlot = 0, _dumpLeft = 0, _dumpPart = 0;
    bool        _dumpTemp = false;
    size_t      _dumpImgLen = 0;
    uint8_t     _dumpImg[Performance::kMaxEncodedSize];   // the image being sent
    uint8_t     _work[Performance::kMaxEncodedSize];      // a slot write being built
    JpMap::Program _dumpProg;                              // the program being sent

    uint8_t     _lastSlot = kNoSlot;
};

} // namespace JT
