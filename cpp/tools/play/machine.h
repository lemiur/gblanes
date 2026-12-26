/* SameBoy, reduced to what the player needs. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct Machine Machine;

typedef struct {
    uint8_t a, f, b, c, d, e, h, l;
    uint16_t sp;
    uint16_t rom_bank;
    uint8_t ram_bank, wram_bank;
} Registers;

typedef struct {
    /* An instruction was fetched and is about to run. */
    void (*step)(void *to, uint16_t pc, uint8_t op);
    /* An interrupt handler is about to run. */
    void (*interrupt)(void *to, uint16_t from, uint16_t handler);
    /* The CPU read or is writing a byte. */
    void (*read)(void *to, uint16_t at, uint8_t value);
    void (*write)(void *to, uint16_t at, uint8_t value);
} Hooks;

enum { SCREEN_WIDTH = 160, SCREEN_HEIGHT = 144 };

Machine *machine_new(const char *rom, const char *boot_rom, bool color, const Hooks *hooks, void *to);
void machine_free(Machine *m);
/* Run one instruction. True if a frame was finished. */
bool machine_step(Machine *m);
bool machine_booted(const Machine *m);
void machine_registers(const Machine *m, Registers *to);
/* Memory as it is, without side effects: work RAM, cartridge RAM, FF80-FFFE. */
const uint8_t *machine_wram(const Machine *m, size_t *size);
const uint8_t *machine_sram(const Machine *m, size_t *size);
const uint8_t *machine_hram(const Machine *m);
const uint8_t *machine_rom(const Machine *m, size_t *size);
uint8_t machine_peek(Machine *m, uint16_t at);
/* Bits: right, left, up, down, A, B, Select, Start. */
void machine_press(Machine *m, uint8_t keys);
const uint32_t *machine_screen(const Machine *m);

#ifdef __cplusplus
}
#endif
