# DMA tests

Run `tests/dma/run.sh` with Bash, Python 3 and C and C++17 compilers. The script builds a temporary copy
of the core and removes it on exit. Set `JOBS` to change the default of four concurrent compiler processes.

The test creates a minimal DS header and uses the HLE BIOS. With both CPUs halted, it drives every DMA channel
of the ARM9 and ARM7 through its registers and the event scheduler. It checks how many units each word count
transfers, including zero for the maximum, with immediate, repeating V-blank and ARM9 GXFIFO timing, along with the
interrupt and enable bit at the end.
