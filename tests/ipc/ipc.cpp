// Checks IPCSYNC and the IPC FIFOs through the real registers and interrupt flags of both CPUs, with the CPUs halted
// Usage: ipc <file for a made-up ROM>; run.sh builds and runs it
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "core.h"

static int fails = 0, checks = 0;
static const char *tag = "";
static Core *c;
static int sender; // 0 = ARM9 sends to ARM7, 1 = ARM7 sends to ARM9

#define EQ(a, b) do { \
    checks++; \
    uint32_t got = (a), want = (b); \
    if (got != want) { \
        fails++; \
        printf("FAIL ARM%d->ARM%d %s, line %d: %s = 0x%X, want 0x%X\n", \
            sender ? 7 : 9, sender ? 9 : 7, tag, __LINE__, #a, got, want); \
    } \
} while (0)

enum {
    SEND_EMPTY = 0x0001, SEND_FULL = 0x0002, SEND_IRQ = 0x0004, SEND_CLEAR = 0x0008,
    RECV_EMPTY = 0x0100, RECV_FULL = 0x0200, RECV_IRQ = 0x0400, ERR = 0x4000, ENABLE = 0x8000
};
enum { IRQ_SYNC = 1 << 16, IRQ_SEND_EMPTY = 1 << 17, IRQ_RECV = 1 << 18 };

static uint16_t syncR(int cpu) { return c->memory.read<uint16_t>(cpu, 0x4000180, false); }
static void syncW(int cpu, uint16_t value) { c->memory.write<uint16_t>(cpu, 0x4000180, value, false); }
static uint16_t cntR(int cpu) { return c->memory.read<uint16_t>(cpu, 0x4000184, false); }
static void cntW(int cpu, uint16_t value) { c->memory.write<uint16_t>(cpu, 0x4000184, value, false); }
static void sendW(int cpu, uint32_t value) { c->memory.write<uint32_t>(cpu, 0x4000188, value, false); }
static uint32_t recvR(int cpu) { return c->memory.read<uint32_t>(cpu, 0x4100000, false); }

// Get and acknowledge a CPU's interrupt flags
static uint32_t ifR(int cpu) {
    uint32_t flags = c->memory.read<uint32_t>(cpu, 0x4000214, false);
    c->memory.write<uint32_t>(cpu, 0x4000214, flags, false);
    return flags;
}

// Empty both FIFOs, acknowledge errors, enable the FIFOs without IRQs, and clear IPCSYNC and the flags
static void clean() {
    for (int cpu = 0; cpu < 2; cpu++) {
        cntW(cpu, ENABLE | SEND_CLEAR | ERR);
        cntW(cpu, ENABLE | ERR);
        syncW(cpu, 0);
        ifR(cpu);
    }
}

static void checkIpc() {
    int s = sender, r = sender ^ 1;

    // Reading the receive FIFO with the FIFOs disabled must not set the error bit; melonDS (NDS.cpp,
    // IPCFIFORECV read) only sets it when IPCFIFOCNT bit 15 is set, and DeSmuME (FIFO.cpp, IPC_FIFOrecv)
    // returns at once when the FIFO is disabled
    tag = "disabled receive";
    clean();
    cntW(r, ERR); // Receiver FIFO disabled, error acknowledged
    EQ(cntR(r) & RECV_EMPTY, RECV_EMPTY);
    recvR(r);
    EQ(cntR(r) & ERR, 0);

    tag = "empty receive error";
    clean();
    EQ(cntR(r) & ERR, 0);
    recvR(r);
    EQ(cntR(r) & ERR, ERR);
    cntW(r, ENABLE | ERR); // Writing the error bit acknowledges it
    EQ(cntR(r) & ERR, 0);

    tag = "send and receive";
    clean();
    sendW(s, 0xDEADBEEF);
    EQ(cntR(s) & SEND_EMPTY, 0);
    EQ(cntR(r) & RECV_EMPTY, 0);
    EQ(recvR(r), 0xDEADBEEF);
    EQ(cntR(s) & SEND_EMPTY, SEND_EMPTY);
    EQ(cntR(r) & RECV_EMPTY, RECV_EMPTY);

    tag = "disabled send ignored";
    clean();
    cntW(s, ERR); // Sender FIFO disabled
    sendW(s, 0x12345678);
    EQ(cntR(s) & ERR, 0);
    EQ(cntR(r) & RECV_EMPTY, RECV_EMPTY);
    cntW(s, ENABLE | ERR);
    recvR(r); // Nothing was queued, so this is an empty read
    EQ(cntR(r) & ERR, ERR);

    // melonDS returns the front word (Peek) for a disabled read without removing it
    tag = "disabled receive peeks";
    clean();
    sendW(s, 0x0BADF00D);
    cntW(r, ERR); // Receiver disables its FIFO with a word waiting
    EQ(recvR(r), 0x0BADF00D);
    EQ(cntR(r) & ERR, 0);
    cntW(r, ENABLE | ERR);
    EQ(recvR(r), 0x0BADF00D); // Still there: the disabled read didn't pop it
    EQ(cntR(r) & RECV_EMPTY, RECV_EMPTY);

    tag = "receive IRQ";
    clean();
    cntW(r, ENABLE | RECV_IRQ | ERR);
    ifR(r);
    sendW(s, 0x11111111);
    EQ(ifR(r) & IRQ_RECV, IRQ_RECV);
    EQ(ifR(s) & (IRQ_SEND_EMPTY | IRQ_RECV), 0);
    sendW(s, 0x22222222); // The FIFO wasn't empty, so no new request
    EQ(ifR(r) & IRQ_RECV, 0);

    tag = "receive IRQ on enable";
    clean();
    sendW(s, 0x33333333);
    ifR(r);
    cntW(r, ENABLE | RECV_IRQ | ERR); // Enabling the IRQ with a word waiting requests it
    EQ(ifR(r) & IRQ_RECV, IRQ_RECV);

    tag = "send empty IRQ";
    clean();
    cntW(s, ENABLE | SEND_IRQ | ERR); // Enabling the IRQ while empty requests it at once
    EQ(ifR(s) & IRQ_SEND_EMPTY, IRQ_SEND_EMPTY);
    sendW(s, 0x44444444);
    EQ(ifR(s) & IRQ_SEND_EMPTY, 0);
    EQ(recvR(r), 0x44444444); // Draining the FIFO requests it on the sender
    EQ(ifR(s) & IRQ_SEND_EMPTY, IRQ_SEND_EMPTY);

    tag = "full FIFO";
    clean();
    for (int i = 0; i < 16; i++) sendW(s, 0xA0000000 + i);
    EQ(cntR(s) & SEND_FULL, SEND_FULL);
    EQ(cntR(r) & RECV_FULL, RECV_FULL);
    sendW(s, 0xFFFFFFFF); // One word too many
    EQ(cntR(s) & ERR, ERR);
    EQ(recvR(r), 0xA0000000);
    EQ(cntR(s) & SEND_FULL, 0);
    EQ(cntR(r) & RECV_FULL, 0);
    for (int i = 1; i < 16; i++) EQ(recvR(r), 0xA0000000 + i);
    EQ(cntR(s) & SEND_EMPTY, SEND_EMPTY);

    tag = "clear FIFO";
    clean();
    sendW(s, 1);
    sendW(s, 2);
    cntW(s, ENABLE | SEND_CLEAR | ERR);
    EQ(cntR(s) & SEND_EMPTY, SEND_EMPTY);
    EQ(cntR(r) & RECV_EMPTY, RECV_EMPTY);
    recvR(r);
    EQ(cntR(r) & ERR, ERR);

    tag = "IPCSYNC";
    clean();
    syncW(r, 0x4000); // Receiver enables the remote IRQ
    ifR(r);
    syncW(s, (0x5 << 8) | 0x2000); // Send data 5 and request the IRQ
    EQ(syncR(s) & 0x0F00, 0x0500);
    EQ(syncR(r) & 0x000F, 0x0005);
    EQ(ifR(r) & IRQ_SYNC, IRQ_SYNC);
    syncW(r, 0); // Receiver disables the remote IRQ
    syncW(s, (0x9 << 8) | 0x2000);
    EQ(syncR(r) & 0x000F, 0x0009);
    EQ(ifR(r) & IRQ_SYNC, 0);
    EQ(syncR(s) & 0x2000, 0); // The request bit doesn't latch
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
        c->memory.write<uint32_t>(i, 0x4000210, 0, false);
    }

    for (sender = 0; sender < 2; sender++) checkIpc();
    printf("%d checks, %d failed\n", checks, fails);
    fflush(stdout);
    _Exit(fails != 0);
}
