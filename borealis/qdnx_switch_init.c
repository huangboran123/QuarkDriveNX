/*
 * Switch runtime initialization for QuarkDriveNX.
 * Based on Borealis switch_wrapper.c, with enlarged BSD TCP receive buffers
 * so high-RTT CDN downloads and online video streams are not capped by libnx's
 * 64 KiB / 256 KiB default TCP window.
 */
#include <stdio.h>
#include <switch.h>
#include <unistd.h>

static int nxlink_sock = -1;

void userAppInit(void)
{
    appletLockExit();

    SocketInitConfig cfg = *(socketGetDefaultInitConfig());
    AppletType at        = appletGetAppletType();
    if (at == AppletType_Application || at == AppletType_SystemApplication)
    {
        cfg.tcp_tx_buf_size     = 0x10000;  // 64 KiB
        cfg.tcp_tx_buf_max_size = 0x40000;  // 256 KiB
        cfg.tcp_rx_buf_size     = 0x40000;  // 256 KiB initial (libnx default: 64 KiB)
        cfg.tcp_rx_buf_max_size = 0x200000; // 2 MiB max (libnx default: 256 KiB)
        cfg.num_bsd_sessions    = 16;
        cfg.sb_efficiency       = 8;
        if (R_FAILED(socketInitialize(&cfg)))
        {
            // Fall back safely if transfer memory is constrained.
            SocketInitConfig fallback = *(socketGetDefaultInitConfig());
            fallback.num_bsd_sessions = 12;
            fallback.sb_efficiency    = 8;
            socketInitialize(&fallback);
        }
    }
    else
    {
        cfg.tcp_rx_buf_size     = 0x20000; // 128 KiB
        cfg.tcp_rx_buf_max_size = 0x80000; // 512 KiB
        cfg.num_bsd_sessions    = 4;
        cfg.sb_efficiency       = 4;
        if (R_FAILED(socketInitialize(&cfg)))
        {
            SocketInitConfig fallback = *(socketGetDefaultInitConfig());
            fallback.num_bsd_sessions = 2;
            fallback.sb_efficiency    = 1;
            socketInitialize(&fallback);
        }
    }

#ifdef DEBUG
    nxlink_sock = nxlinkStdio();
#endif

    romfsInit();
    plInitialize(PlServiceType_User);
    setsysInitialize();
    setInitialize();
    psmInitialize();
    nifmInitialize(NifmServiceType_User);
    lblInitialize();
}

void userAppExit(void)
{
    lblExit();
    nifmExit();
    psmExit();
    setExit();
    setsysExit();
    plExit();
    romfsExit();

    if (nxlink_sock != -1)
        close(nxlink_sock);

    socketExit();
    appletUnlockExit();
}
