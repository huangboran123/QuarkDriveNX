#pragma once

#if defined(QDNX_QUALITY_FIX) && !defined(QDNX_SPEED_DIAG)
#error The standalone quality fix keeps the existing Wili UI and home speed diagnostic.
#endif

#if defined(QDNX_SPEED_DIAG) && (!defined(QDNX_WILI_OSD) || !defined(QDNX_NATIVE_NET))
#error The Quark speed test uses the native HTTPS reader of the OpenGL fullscreen edition.
#endif

#if defined(QDNX_WILI_OSD) && (!defined(QDNX_WILI_CORE) || !defined(QDNX_HLS))
#error The fullscreen wiliwili overlay is built on the wiliwili OpenGL and cloud streaming target.
#endif

#if defined(QDNX_WILI_CORE) && (!defined(QDNX_WILI_OPENGL) || defined(QDNX_GL_FIX) || !defined(QDNX_PIPELINE_DIAG))
#error The upstream MPVCore uses the regular OpenGL renderer, never the shared-context worker.
#endif

#if defined(QDNX_WINDOW_SWAP) && (!defined(QDNX_WILI_CORE) || defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT))
#error Window swap receipts require the regular OpenGL MPVCore, not the USB lab scheduler.
#endif

#if defined(QDNX_SAVE_TIMING) && (!defined(QDNX_STREAM_SAVE) || !defined(QDNX_SPEED_DIAG))
#error SD save timing is displayed in the home speed diagnostic of the single-GET edition.
#endif

#if defined(QDNX_RANGE_DIAG) && (!defined(QDNX_SPEED_DIAG) || !defined(QDNX_NATIVE_NET) || !defined(QDNX_PC_DOWNLOAD))
#error Authorized range diagnostics require the PC download route and native scoped HTTPS.
#endif

#if defined(QDNX_WILI_OPENGL) && (defined(QDNX_DEKO3D) || !defined(QDNX_WILI_EDITION) || !defined(QDNX_TRY_HW) || !defined(QDNX_WILI_SETTINGS))
#error The wiliwili OpenGL edition needs the GL player and must not enable Deko3D.
#endif
// Cloud variants are a source capability, not a property of the graphics API.
#if defined(QDNX_HLS) && (defined(QDNX_DEKO3D) || defined(QDNX_WILI_OPENGL))
#define QDNX_CLOUD_QUALITY_UI 1
#endif
