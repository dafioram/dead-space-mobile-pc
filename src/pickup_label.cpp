#include "pickup_label.h"

#include <bit>

#include "elf_loader.h"
#include "log.h"
#include "memory.h"

namespace pickup_label {
bool install(int screen_h) {
    // GameObjectPickup::onUpdatePostCamera scales the panel down when it is taller than Tweaks::get() +0xd80. The three
    // instructions that load this number into s15 load ours instead. PickupQuad::refresh sets the size of the picture.
    constexpr u32 kLimit = 0x12f488, kSize = 0x1ceb44;
    if (elf::find("_ZN16GameObjectPickup18onUpdatePostCameraEi") != mem::ELF_BASE + 0x12ee14 ||
        elf::find("_ZN10PickupQuad7refreshERKN5eastl13intrusive_ptrIN3m3g8RendererEEE") != mem::ELF_BASE + 0x1ceb14) {
        LOGW("item labels: unsupported library; their size stays fixed");
        return false;
    }
    const struct {
        u32 offset, expected;
    } guards[] = {
        {kLimit, 0xeb0400ca}, {kLimit + 4, 0xe2800d36}, {kLimit + 8, 0xedd07a00},  // BL Tweaks::get; ADD r0,#0xd80; VLDR s15,[r0]
        {kSize, 0x03a01c01},  {kSize + 4, 0x13a01080},                             // MOVEQ r1,#256; MOVNE r1,#128
    };
    for (const auto& g : guards) {
        const u32 address = mem::ELF_BASE + g.offset;
        if (!mem::range_mapped(address, 4) || mem::r32(address) != g.expected) {
            LOGW("item labels: unsupported instruction at +%x; their size stays fixed", g.offset);
            return false;
        }
    }
    const auto mov = [](u32 opcode, u32 value) { return opcode | (value >> 12 & 0xf) << 16 | (value & 0xfff); };  // to r0
    const u32 bits = std::bit_cast<u32>(limit(screen_h));
    mem::w32(mem::ELF_BASE + kLimit, mov(0xe3000000, bits & 0xffff));    // MOVW
    mem::w32(mem::ELF_BASE + kLimit + 4, mov(0xe3400000, bits >> 16));   // MOVT
    mem::w32(mem::ELF_BASE + kLimit + 8, 0xee070a90);                    // VMOV s15,r0
    const int size = texture_size(screen_h);
    mem::w32(mem::ELF_BASE + kSize, 0x03a01000 | (size == 1024 ? 0xb01 : 0xc00 | u32(size) >> 8));  // MOVEQ r1,#size
    LOGI("item labels: up to %.0f pixels tall, drawn at %d x %d", double(limit(screen_h)), size, size);
    return true;
}

bool install_panels() {
    // LayerGameWorld::getPickupQuad: all are in use, and there are at least 4 -> none for this item. The list itself can grow.
    constexpr u32 kFull = 0xb2fc8;
    constexpr u32 kCompare = 0xe3500000;  // CMP r0, #; followed by BLE -> make another one
    const u32 address = mem::ELF_BASE + kFull;
    if (elf::find("_ZN14LayerGameWorld13getPickupQuadEv") != mem::ELF_BASE + 0xb2f3c || !mem::range_mapped(address, 8) ||
        mem::r32(address) != (kCompare | u32(kGamePanels - 1)) || mem::r32(address + 4) != 0xda000029) {
        LOGW("item labels: unsupported library; only %d items at a time can be picked up", kGamePanels);
        return false;
    }
    mem::w32(address, kCompare | u32(kPanels - 1));
    return true;
}
}  // namespace pickup_label
