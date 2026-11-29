/*
 * Atari Gamestation Go direct DRM presenter for the software renderer.
 *
 * Only compiled when YQ2_GAMESTATION_GO is defined (WITH_GSG_DRM=yes).
 */

#ifndef SRC_CLIENT_REFRESH_SOFT_GSG_DRM_H_
#define SRC_CLIENT_REFRESH_SOFT_GSG_DRM_H_

#include <stdint.h>

#include <SDL2/SDL.h>

/* Takes over the connected (preferably HDMI) connector through the DRM
   fd owned by SDL's KMSDRM driver. Returns 1 on success, 0 if the
   caller should fall back to a regular SDL renderer. */
int GSGDRM_Init(SDL_Window *window);

/* Size of the display the presenter will use (the connected HDMI output,
   else the panel), queryable before any SDL window exists. Returns 0 if
   unknown. */
int GSGDRM_GetOutputSize(int *width, int *height);

/* Restores the original CRTC and releases all DRM resources. */
void GSGDRM_Shutdown(void);

/* Scales an RGB565 frame to the connector's native mode and page-flips. */
void GSGDRM_Present(const uint16_t *frame, int width, int height);

#endif
