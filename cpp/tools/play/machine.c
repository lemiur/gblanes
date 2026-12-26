#define GB_INTERNAL
#include "machine.h"

#include <stdlib.h>

#include "Core/gb.h"

struct Machine {
    GB_gameboy_t *gb;
    Hooks hooks;
    void *to;
    bool frame;
    uint32_t screen[256 * 224];
};

static Machine *of(GB_gameboy_t *gb) { return GB_get_user_data(gb); }

static void on_step(GB_gameboy_t *gb, uint16_t pc, uint8_t op)
{
    Machine *m = of(gb);
    if (gb->boot_rom_finished) m->hooks.step(m->to, pc, op);
}

static void on_interrupt(GB_gameboy_t *gb, uint16_t from, uint16_t to)
{
    Machine *m = of(gb);
    if (gb->boot_rom_finished) m->hooks.interrupt(m->to, from, to);
}

static uint8_t on_read(GB_gameboy_t *gb, uint16_t at, uint8_t value)
{
    Machine *m = of(gb);
    if (gb->boot_rom_finished && !gb->in_dma_read && !gb->hdma_in_progress) m->hooks.read(m->to, at, value);
    return value;
}

static bool on_write(GB_gameboy_t *gb, uint16_t at, uint8_t value)
{
    Machine *m = of(gb);
    if (gb->boot_rom_finished) m->hooks.write(m->to, at, value);
    return true;
}

static void on_vblank(GB_gameboy_t *gb, GB_vblank_type_t type)
{
    (void)type;
    of(gb)->frame = true;
}

static uint32_t rgb(GB_gameboy_t *gb, uint8_t r, uint8_t g, uint8_t b)
{
    (void)gb;
    return (uint32_t)r << 16 | (uint32_t)g << 8 | b;
}

static void quiet(GB_gameboy_t *gb, const char *text, GB_log_attributes_t attributes)
{
    (void)gb, (void)text, (void)attributes;
}

Machine *machine_new(const char *rom, const char *boot_rom, bool color, const Hooks *hooks, void *to)
{
    /* The same start every time. */
    GB_random_set_enabled(false);
    Machine *m = calloc(1, sizeof(*m));
    m->hooks = *hooks;
    m->to = to;
    m->gb = GB_init(GB_alloc(), color ? GB_MODEL_CGB_E : GB_MODEL_DMG_B);
    GB_set_user_data(m->gb, m);
    GB_set_log_callback(m->gb, quiet);
    GB_set_pixels_output(m->gb, m->screen);
    GB_set_rgb_encode_callback(m->gb, rgb);
    GB_set_vblank_callback(m->gb, on_vblank);
    GB_set_turbo_mode(m->gb, true, true);
    GB_set_execution_callback(m->gb, on_step);
    GB_set_interrupt_callback(m->gb, on_interrupt);
    GB_set_read_memory_callback(m->gb, on_read);
    GB_set_write_memory_callback(m->gb, on_write);
    if (GB_load_boot_rom(m->gb, boot_rom) || GB_load_rom(m->gb, rom)) {
        machine_free(m);
        return NULL;
    }
    return m;
}

void machine_free(Machine *m)
{
    GB_free(m->gb);
    GB_dealloc(m->gb);
    free(m);
}

bool machine_step(Machine *m)
{
    m->frame = false;
    GB_run(m->gb);
    return m->frame;
}

bool machine_booted(const Machine *m) { return m->gb->boot_rom_finished; }

void machine_registers(const Machine *m, Registers *to)
{
    const GB_gameboy_t *gb = m->gb;
    *to = (Registers){gb->a, gb->f, gb->b, gb->c, gb->d, gb->e, gb->h, gb->l, gb->sp,
                      (uint16_t)(gb->mbc_rom_bank & (gb->rom_size / 0x4000 - 1)), gb->mbc_ram_bank,
                      GB_is_cgb(gb) ? gb->cgb_ram_bank : 1};
}

const uint8_t *machine_wram(const Machine *m, size_t *size)
{
    *size = GB_is_cgb(m->gb) ? 0x8000 : 0x2000;
    return m->gb->ram;
}

const uint8_t *machine_sram(const Machine *m, size_t *size)
{
    *size = m->gb->mbc_ram_size;
    return m->gb->mbc_ram;
}

const uint8_t *machine_hram(const Machine *m) { return m->gb->hram; }

const uint8_t *machine_rom(const Machine *m, size_t *size)
{
    *size = m->gb->rom_size;
    return m->gb->rom;
}

uint8_t machine_peek(Machine *m, uint16_t at)
{
    /* The hooks must not see this. */
    GB_set_read_memory_callback(m->gb, NULL);
    const uint8_t value = GB_safe_read_memory(m->gb, at);
    GB_set_read_memory_callback(m->gb, on_read);
    return value;
}

void machine_press(Machine *m, uint8_t keys) { GB_set_key_mask(m->gb, keys); }

const uint32_t *machine_screen(const Machine *m) { return m->screen; }
