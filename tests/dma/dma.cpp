// Checks DMA word counts through the real registers, scheduler and interrupt flags of both CPUs, with the CPUs halted
// Usage: dma <file for a made-up ROM>; run.sh builds and runs it
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "core.h"

static int fails = 0, checks = 0;
static char tag[64] = "";
static Core *c;
static int cpu;

#define EQ(a, b) do { \
    checks++; \
    uint32_t got = (a), want = (b); \
    if (got != want) { \
        fails++; \
        printf("FAIL ARM%d %s, line %d: %s = 0x%X, want 0x%X\n", cpu ? 7 : 9, tag, __LINE__, #a, got, want); \
    } \
} while (0)

// Every transfer goes from increasing addresses in main RAM to a fixed one outside it, which is left with the last unit
static const uint32_t SRC = 0x2000000, FRAME = 355 * 6 * 263;
static const uint32_t DST_FIXED = 2 << 21, REPEAT = BIT(25), WORDS = BIT(26), GXFIFO = 7 << 27, IRQ = BIT(30), ENABLE = BIT(31);
static uint32_t vblank() { return cpu ? BIT(28) : BIT(27); } // The ARM7 has no lowest mode bit
static uint32_t dst() { return cpu ? 0x3800100 : 0x3000100; }

static uint32_t r32(uint32_t address) { return c->memory.read<uint32_t>(cpu, address, false); }
static void w32(uint32_t address, uint32_t value) { c->memory.write<uint32_t>(cpu, address, value, false); }
static uint32_t reg(int channel) { return 0x40000B0 + channel * 12; }
static uint32_t control(int channel) { return r32(reg(channel) + 8); }

// Get and acknowledge the DMAs' interrupt flags, as a bit for each channel
static uint32_t irqs() {
    uint32_t flags = r32(0x4000214) & 0xF00;
    w32(0x4000214, flags);
    return flags >> 8;
}

// Run what's scheduled for a number of cycles, the way the core does with both CPUs halted
static void run(uint32_t cycles) {
    uint32_t end = c->globalCycles + cycles;
    while (c->events[0].cycles <= end) {
        c->globalCycles = c->events[0].cycles;
        c->tasks[c->events[0].task]();
        c->events.popFront();
    }
    c->globalCycles = end;
}

// Write a unit of the source, numbered from its start; main RAM repeats every 4MB
static void unit(uint32_t index, bool words, uint32_t value) {
    if (words) w32(SRC + index * 4, value);
    else c->memory.write<uint16_t>(cpu, SRC + index * 2, value, false);
}

// Mark the last unit a transfer should take, and the ones around it
static void mark(uint32_t last, bool words) {
    if (last) unit(last - 1, words, 0x1111);
    unit(last + 1, words, 0x3333);
    unit(last, words, 0x2222);
    w32(dst(), 0xDEAD);
}

static void start(const char *name, int channel, uint32_t count, uint32_t flags) {
    snprintf(tag, sizeof(tag), "channel %d %s, count 0x%X", channel, name, count);
    w32(reg(channel) + 8, 0);
    run(16);
    irqs();
    w32(reg(channel), SRC);
    w32(reg(channel) + 4, dst());
    w32(reg(channel) + 8, ENABLE | IRQ | DST_FIXED | flags | count);
}

static void checkCounts(int channel) {
    // A count of zero is the highest one plus one: 0x200000 on the ARM9, and 0x4000 or, for channel 3, 0x10000 on the ARM7
    const uint32_t most = !cpu ? 0x200000 : (channel == 3) ? 0x10000 : 0x4000;
    const uint32_t counts[] = { 1, 5, most - 1, 0 };

    for (uint32_t count : counts) {
        const uint32_t units = count ? count : most;
        for (int words = 0; words < 2; words++) {
            // Each transfer ends by itself, with one interrupt, and leaves the count in the register alone
            mark(units - 1, words);
            start(words ? "words" : "half-words", channel, count, words ? WORDS : 0);
            EQ(r32(dst()), 0xDEAD); EQ(irqs(), 0);
            run(16);
            EQ(r32(dst()), 0x2222); EQ(irqs(), BIT(channel));
            EQ(control(channel), IRQ | DST_FIXED | (words ? WORDS : 0) | count);
        }

        // Repeating at V-blank takes the count again each time, carrying on from the source
        mark(units - 1, false);
        start("repeating", channel, count, vblank() | REPEAT);
        for (int i = 1; i <= 3; i++) {
            run(FRAME);
            EQ(r32(dst()), 0x2222); EQ(irqs(), BIT(channel)); EQ(control(channel) >> 31, 1);
            mark(units * (i + 1) - 1, false);
        }
        w32(reg(channel) + 8, 0);
        run(FRAME); EQ(r32(dst()), 0xDEAD); EQ(irqs(), 0);

        // GXFIFO mode takes 112 units at a time until the count runs out, with one interrupt at the end
        if (cpu) continue;
        mark(units - 1, true);
        start("in GXFIFO mode", channel, count, GXFIFO | WORDS);
        run(units / 112 + 16);
        EQ(r32(dst()), 0x2222); EQ(irqs(), BIT(channel)); EQ(control(channel) >> 31, 0);
    }
}

int main(int argc, char **argv) {
    // Boot a ROM with nothing but a header, using the HLE BIOS and generated firmware
    if (argc < 2) return 2;
    static uint8_t rom[0x8000];
    rom[0x21] = 0x40; rom[0x31] = 0x40; // Code offsets
    rom[0x27] = rom[0x2B] = 0x02; // ARM9 entry and address
    rom[0x37] = 0x03; rom[0x36] = 0x80; rom[0x3B] = 0x03; rom[0x3A] = 0x80; // ARM7 entry and address
    rom[0x2C] = rom[0x3C] = 4; // Code sizes
    FILE *file = fopen(argv[1], "wb");
    if (!file || fwrite(rom, 1, sizeof(rom), file) != sizeof(rom) || fclose(file)) return 2;
    Settings::directBoot = true;
    Settings::dsiMode = false;
    Settings::threaded2D = false;
    Settings::threaded3D = 0;
    Settings::jit = false;
    try {
        c = new Core(argv[1]);
    }
    catch (CoreError e) {
        printf("core error %d\n", int(e));
        return 2;
    }
    for (int i = 0; i < 2; i++) {
        c->interpreter[i].halt(0);
        c->memory.write<uint32_t>(i, 0x4000208, 0, false); // No interrupts, only their flags
    }
    c->memory.write<uint8_t>(0, 0x4000247, 0, false); // Shared WRAM to the ARM9
    // A newly created engine already has space for a GXFIFO DMA before any command is sent
    EQ(r32(0x4000600) & (BIT(25) | BIT(26)), BIT(25) | BIT(26));
    run(FRAME);

    for (cpu = 0; cpu < 2; cpu++) {
        for (int channel = 0; channel < 4; channel++) checkCounts(channel);
    }
    printf("%d checks, %d failed\n", checks, fails);
    fflush(stdout);
    _Exit(fails != 0);
}
