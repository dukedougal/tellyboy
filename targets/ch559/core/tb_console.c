/* tb_console.c -- tellyboy/console.h on the CH559: text to and from the computer over the micro-USB, on the telemetry
 * device (core/ch559_telemetry.c) the board already is for its reports, with its bulk OUT sink.
 *
 * WHERE IT CAME FROM. The calls' meaning is components/console/src/console.c's, the 32-bit boards' (nothing written,
 * read or connected until begin; a write takes what fits and says how much; a read returns what has arrived; the host
 * is held back, never a character dropped). That file is not compiled here: on the 8051 its state and its port
 * contract's parameters would take internal RAM for good, and this port's console costs none (its state is external
 * RAM; its calls are TB_STACK_CALL). The link is the telemetry device's, unchanged but for one call that
 * frames a packet straight into the endpoint (ch559_telemetry_post_frame).
 *
 * THE FRAME, both ways, inside the telemetry protocol (core/ch559_telemetry.h): byte 0 TB_CONSOLE_FRAME_MARK, byte 1 the
 * characters that follow, then those characters; at most CH559_TELEMETRY_ENDPOINT_SIZE - 2 a packet. The board posts
 * them on the IN endpoint (0x82), where a program's other reports also go, told apart by the mark; the host sends them
 * to the sink (endpoint 0x03), which the board arms only while it has room, so the host waits rather than lose one.
 * The host side is tools/stream_send.py --console.
 *
 * ITS ONE BUFFER is the received packet's landing place, 64 bytes at an even address (USB DMA, datasheet §16.4), placed
 * by the program's sources.mk (TB_CONSOLE_XRAM), as are the telemetry's own (CH559_TELEMETRY_XRAM).
 * THE USB CONTROLLER IS ONE, shared with tellyboy/file.h's USB host (docs/API.md D4): whichever of the two starts
 * second is refused with TB_ERR_BUSY, the board's capacity. The controller's own mode bits are the record of who holds
 * it (USB_CTRL: core/ch559_usb_stick.c sets bUC_HOST_MODE when the file capability starts, tb_file_end clears it, core/ch559_telemetry.c
 * bUC_DEV_PU_EN in device mode), so the two modules share no variable and a program with neither pays nothing.
 * Main program only. */
#include "CH559.h"
#include <stdint.h>
#include "ch559_system.h"     /* CH559_USB_DMA_ALIGNMENT */
#include "ch559_telemetry.h"
#include <tellyboy/console.h>

#ifndef CH559_TELEMETRY_SINK
#error "the console's input is the telemetry device's sink: build with CH559_TELEMETRY_SINK (the Makefile does)"
#endif
#ifndef TB_CONSOLE_XRAM
#error "define TB_CONSOLE_XRAM: the received packet lands by USB DMA at an even address the program's XRAM map gives"
#endif
_Static_assert(TB_CONSOLE_XRAM % CH559_USB_DMA_ALIGNMENT == 0u, "the console's packet is at an even address");
#define TB_CONSOLE_FRAME_MARK    0x43u         /* 'C': a console frame (tools/stream_send.py --console) */
#define CONSOLE_PACKET_BYTES     CH559_TELEMETRY_ENDPOINT_SIZE
#define CONSOLE_TEXT_MAX         (CONSOLE_PACKET_BYTES - CH559_TELEMETRY_FRAME_HEADER_BYTES)
/* the USB host holds the controller: tellyboy/file.h started first (core/CH559.h USB_CTRL: bUC_HOST_MODE, 1 = host) */
#define USB_HELD_BY_HOST()       ((USB_CTRL & bUC_HOST_MODE) != 0u)

__xdata __at (TB_CONSOLE_XRAM) static uint8_t console_received[CONSOLE_PACKET_BYTES];

static __xdata uint8_t console_started, console_armed;
static __xdata uint8_t received_at, received_end;     /* the characters of the landed frame not yet read */
static __xdata unsigned text_length;

int tb_console_begin(void)
{
    if(console_started) return TB_OK;
    if(USB_HELD_BY_HOST()) return TB_ERR_BUSY;
    ch559_telemetry_init();
    console_started = 1u; console_armed = 0u; received_at = 0u; received_end = 0u;
    return TB_OK;
}

/* THE END (console.h): the device lets go of the bus, the reverse of ch559_telemetry_init's last steps -- its interrupt
 * off, the port and the D+ pull-up off (the host sees it unplugged), the SIE and FIFO reset, the controller left in
 * neither mode (datasheet §16.4: UDEV_CTRL bUD_PORT_EN, USB_CTRL bUC_DEV_PU_EN), so <tellyboy/file.h> may begin. */
void tb_console_end(void)
{
    if(!console_started) return;
    IE_USB = 0;
    USB_INT_EN = 0u;
    UDEV_CTRL  = 0u;
    USB_CTRL   = bUC_RESET_SIE | bUC_CLR_ALL;
    USB_CTRL   = 0u;
    console_started = 0u;
}

/* the sink carries the host's text, the device knows when the host has configured it, and the host waits for room */
int tb_console_get_info(tb_console_info_t TB_FAR *info)
{
    if(!info) return TB_ERR_REFUSED;
    info->flags = TB_CONSOLE_CAN_READ | TB_CONSOLE_CAN_TELL | TB_CONSOLE_HOLDS_HOST;   /* the sink is armed only with room */
    return TB_OK;
}

int tb_console_connected(void)
{
    return (console_started && ch559_telemetry_ready()) ? 1 : 0;
}

unsigned tb_console_write(const char *text) TB_STACK_CALL
{
    if(!console_started || !text || !ch559_telemetry_ready()) return 0u;
    for(text_length = 0u; text[text_length] != '\0' && text_length < CONSOLE_TEXT_MAX; text_length++){ }
    if(!text_length) return 0u;
    return ch559_telemetry_post_frame(TB_CONSOLE_FRAME_MARK, text, (uint8_t)text_length);
}

unsigned tb_console_read(char TB_FAR *buffer, unsigned capacity) TB_STACK_CALL
{
    unsigned taken = 0u;
    if(!console_started || !buffer) return 0u;
    if(ch559_telemetry_sink_reset()){                   /* the host started over: whatever was landing is gone */
        ch559_telemetry_sink_restart();
        console_armed = 0u; received_at = 0u; received_end = 0u;
    }
    if(console_armed && ch559_telemetry_sink_idle()){   /* a frame has landed */
        console_armed = 0u;
        /* the frame's count bounded by what landed as well as by the packet: a short packet's tail is the last one's */
        if(ch559_telemetry_sink_length() >= CH559_TELEMETRY_FRAME_HEADER_BYTES
           && console_received[CH559_TELEMETRY_FRAME_MARK_AT] == TB_CONSOLE_FRAME_MARK
           && console_received[CH559_TELEMETRY_FRAME_COUNT_AT]
                  <= (uint8_t)(ch559_telemetry_sink_length() - CH559_TELEMETRY_FRAME_HEADER_BYTES)){
            received_at = CH559_TELEMETRY_FRAME_HEADER_BYTES;
            received_end = (uint8_t)(CH559_TELEMETRY_FRAME_HEADER_BYTES + console_received[CH559_TELEMETRY_FRAME_COUNT_AT]);
        }
    }
    while(taken < capacity && received_at < received_end) buffer[taken++] = (char)console_received[received_at++];
    /* all of it read: open the sink to the next (the host waits on it until then) */
    if(!console_armed && received_at >= received_end && ch559_telemetry_ready())
        console_armed = ch559_telemetry_sink_arm(console_received);
    return taken;
}
