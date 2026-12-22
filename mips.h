#pragma once
#include <stdint.h>
typedef struct { uint8_t *ram, *ram2; int64_t r[32], hi, lo; } Mips;   // ram: 512 KB at 0, ram2: 10 MB at 08000000
uint32_t mips_run(Mips *m, uint32_t entry, uint32_t end, const uint32_t *skip, int skips, int64_t limit, int64_t *count);   // until end, an instruction it lacks, or limit; gives the pc
