# IPC tests

Run `tests/ipc/run.sh` with Bash, Python 3 and C and C++17 compilers. The script builds a temporary copy
of the core and removes it on exit. Set `JOBS` to change the default of four concurrent compiler processes.

The test creates a minimal DS header and uses the HLE BIOS. With both CPUs halted, it drives the IPCSYNC
and IPC FIFO registers in both directions (ARM9 to ARM7 and ARM7 to ARM9). It checks transfers, empty and
full status, FIFO clear, the error bit, the send-empty, receive and IPCSYNC interrupts, and reads and
writes with the FIFOs disabled.

Expected behavior for a receive with the FIFOs disabled follows melonDS (`src/NDS.cpp`, the `0x04100000`
read) and DeSmuME (`src/FIFO.cpp`, `IPC_FIFOrecv`): the read does not pop the FIFO and does not set the
IPCFIFOCNT error bit. The error bit is set only by an empty read or a full write with the FIFOs enabled.
