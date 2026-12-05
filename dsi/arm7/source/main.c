// Kindred Gold Wi-Fi setup for DSi, ARM7. Based on the default ARM7 of BlocksDS (Zlib).
// On request of the ARM9, reads the Wi-Fi firmware file of the console (title 0003000F-484E4341, content/*.app) with the
// read-only NAND reader of nand_ro.c into a buffer of the ARM9.
#include <nds.h>

struct KgNandDiag {
    u32 step, status, ocr, cid0, part, fileSize, apps, refused;
};
u32 kgNandReadWifiFw(u8 *out, u32 max, struct KgNandDiag *diag);

// shared with the ARM9
struct KgShared {
    u32 ack;   // 31 when the read is over
    u8 *buf;   // destination of the file
    u32 max;   // size of the destination
    u32 nd[8]; // struct KgNandDiag
};

static volatile bool exit_loop = false;

static void power_button_callback(void)
{
    exit_loop = true;
}

static void vblank_handler(void)
{
    inputGetAndSend();
}

static void NandCmd(u32 value, void *userdata)
{
    (void)userdata;
    volatile struct KgShared *kg = (volatile struct KgShared *)value;
    if (!kg || !kg->buf || !kg->max)
        return;
    struct KgNandDiag diag;
    kgNandReadWifiFw(kg->buf, kg->max, &diag);
    for (u32 i = 0; i < 8; i++)
        kg->nd[i] = ((u32 *)&diag)[i];
    kg->ack = 31;
}

int main(void)
{
    enableSound();
    readUserSettings();
    ledBlink(0);
    touchInit();
    irqInit();
    fifoInit();
    installSoundFIFO();
    installSystemFIFO();
    fifoSetValue32Handler(FIFO_USER_04, NandCmd, 0);
    setPowerButtonCB(power_button_callback);
    initClockIRQTimer(LIBNDS_DEFAULT_TIMER_RTC);
    irqSet(IRQ_VBLANK, vblank_handler);
    irqEnable(IRQ_VBLANK);
    while (!exit_loop)
        swiWaitForVBlank();
    return 0;
}
