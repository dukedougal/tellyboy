/* tb_storage.c — tellyboy/storage.h on the CH559: the board's own non-volatile memory is the part's DataFlash,
 * F000h-F3FFh (datasheet §6.2: 1 KB, byte read, 16-bit write, one 1 KB block erase). The program's code ends below it
 * (the Makefile's --code-size, CODE_SIZE = DATA_FLASH_ADDR), so a write never lands on code.
 *
 * READ is MOVC through code space (§6.5 step 3). ERASE AND WRITE follow §6.5: safe mode opens GLOBAL_CFG's bDATA_WE,
 * ROM_ADDR names the place (ROM_STATUS bROM_ADDR_OK says the address is one the operation accepts), ROM_CTRL runs the
 * command, and ROM_STATUS's bROM_CMD_ERR and bROM_CMD_TOUT say whether it took; safe mode closes the write enable
 * again. Interrupts are held off only across the two safe-mode windows, as WCH's DataFlash example does (a write to
 * GLOBAL_CFG fails if an interrupt falls inside the window).
 *
 * THE CPU STOPS WHILE THE FLASH WORKS (§6.5: "the program will suspend during the operation"): every interrupt with
 * it, the picture's included, so an erase or a write is a pause in the picture and the sound for that long. That is
 * this part's capacity; storage.h is for a save now and then, never for a stream. Main program only. */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"     /* SAFE_MOD_UNLOCK_FIRST/_SECOND, SAFE_MOD_LOCK */
#include <tellyboy/storage.h>

#define STORAGE_BYTES        (BOOT_LOAD_ADDR - DATA_FLASH_ADDR)   /* §6.2, Figure 6.1: F000h-F3FFh */
#define STORAGE_ERASE_BYTES  1024u                               /* §6.2: "block (1K byte) erase" */
#define FLASH_WORD_BYTES     2u                                  /* §6.2: "dual-byte (16 bit) write" */
#define FLASH_RESULT_FAILED  (bROM_CMD_ERR | bROM_CMD_TOUT)      /* §6.4 ROM_STATUS: an unknown command, or a timeout */
_Static_assert(STORAGE_BYTES == STORAGE_ERASE_BYTES, "the DataFlash is one erase block");
_Static_assert(TB_STORAGE_WRITE_UNIT % FLASH_WORD_BYTES == 0u, "a write unit is whole flash words");

static __xdata uint16_t storage_at, storage_end;
static const uint8_t * __xdata storage_source;
static __xdata uint8_t * __xdata storage_destination;
static __xdata uint8_t storage_failed;

/* bDATA_WE in GLOBAL_CFG, set or cleared through safe mode with interrupts held off for the window */
static void data_flash_write_enable(uint8_t enable)
{
    uint8_t interrupts_were_enabled = EA;
    EA = 0;
    SAFE_MOD = SAFE_MOD_UNLOCK_FIRST;
    SAFE_MOD = SAFE_MOD_UNLOCK_SECOND;
    if(enable) GLOBAL_CFG |= bDATA_WE; else GLOBAL_CFG &= (uint8_t)~bDATA_WE;
    SAFE_MOD = SAFE_MOD_LOCK;
    EA = interrupts_were_enabled;
}

/* one command at storage_at: refused before it runs if the part does not accept the address; failed if it reports so */
static void data_flash_command(uint8_t command)
{
    ROM_ADDR = storage_at;
    if(!(ROM_STATUS & bROM_ADDR_OK)){ storage_failed = 1u; return; }
    ROM_CTRL = command;                       /* the CPU waits here until the flash is done */
    if(ROM_STATUS & FLASH_RESULT_FAILED) storage_failed = 1u;
}

unsigned long tb_storage_size(void) { return STORAGE_BYTES; }
unsigned long tb_storage_erase_unit(void) { return STORAGE_ERASE_BYTES; }

int tb_storage_read(unsigned long offset, void TB_FAR *buffer, unsigned length)
{
    if(!buffer || offset > STORAGE_BYTES || length > STORAGE_BYTES - offset) return TB_ERR_REFUSED;
    storage_destination = (__xdata uint8_t *)buffer;
    for(storage_at = 0u; storage_at < length; storage_at++)
        storage_destination[storage_at] = ((__code const uint8_t *)(DATA_FLASH_ADDR + (uint16_t)offset))[storage_at];
    return TB_OK;
}

int tb_storage_erase(unsigned long offset, unsigned long length)
{
    if(offset > STORAGE_BYTES || length > STORAGE_BYTES - offset || offset % STORAGE_ERASE_BYTES
       || length % STORAGE_ERASE_BYTES) return TB_ERR_REFUSED;
    storage_failed = 0u;
    data_flash_write_enable(1u);
    for(storage_at = DATA_FLASH_ADDR + (uint16_t)offset, storage_end = storage_at + (uint16_t)length;
        storage_at < storage_end && !storage_failed; storage_at += STORAGE_ERASE_BYTES)
        data_flash_command(ROM_CMD_ERASE);
    data_flash_write_enable(0u);
    return storage_failed ? TB_ERR_REFUSED : TB_OK;
}

/* each flash word little-endian, as the part reads its bytes (§6.4: ROM_DATA, low byte first). `data` is a generic
 * pointer: the bytes may be in external RAM or in code memory (a table a program saves) */
int tb_storage_write(unsigned long offset, const void *data, unsigned length)
{
    if(!data || offset > STORAGE_BYTES || length > STORAGE_BYTES - offset || offset % TB_STORAGE_WRITE_UNIT
       || length % TB_STORAGE_WRITE_UNIT) return TB_ERR_REFUSED;
    storage_failed = 0u;
    storage_source = (const uint8_t *)data;
    data_flash_write_enable(1u);
    for(storage_at = DATA_FLASH_ADDR + (uint16_t)offset, storage_end = storage_at + (uint16_t)length;
        storage_at < storage_end && !storage_failed; storage_at += FLASH_WORD_BYTES, storage_source += FLASH_WORD_BYTES){
        ROM_DATA_L = storage_source[0];
        ROM_DATA_H = storage_source[1];
        data_flash_command(ROM_CMD_PROG);
    }
    data_flash_write_enable(0u);
    return storage_failed ? TB_ERR_REFUSED : TB_OK;
}
