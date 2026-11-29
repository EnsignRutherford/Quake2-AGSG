/*
 * Atari Gamestation Go direct DRM presenter for the software renderer.
 *
 * The vendor SDL KMSDRM renderer path is unreliable on the Gamestation's
 * Mali r7p0 blob: it can route the HDMI CRTC to the panel, crashes in the
 * window surface blit at 1080p and is very slow. The working native
 * launchers render into DRM dumb buffers and page-flip them instead. We do
 * the same, borrowing the DRM fd SDL's KMSDRM driver already owns (so there
 * is no master conflict) and using only the stable kernel UAPI ioctls (no
 * libdrm dependency).
 */

#if defined(YQ2_GAMESTATION_GO) && !defined(USE_SDL3)

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <SDL2/SDL_syswm.h>

#include "header/local.h"
#include "header/gsg_drm.h"

struct gsg_modeinfo
{
	uint32_t clock;
	uint16_t hdisplay, hsync_start, hsync_end, htotal, hskew;
	uint16_t vdisplay, vsync_start, vsync_end, vtotal, vscan;
	uint32_t vrefresh;
	uint32_t flags;
	uint32_t type;
	char name[32];
};

struct gsg_card_res
{
	uint64_t fb_id_ptr, crtc_id_ptr, connector_id_ptr, encoder_id_ptr;
	uint32_t count_fbs, count_crtcs, count_connectors, count_encoders;
	uint32_t min_width, max_width, min_height, max_height;
};

struct gsg_crtc
{
	uint64_t set_connectors_ptr;
	uint32_t count_connectors;
	uint32_t crtc_id;
	uint32_t fb_id;
	uint32_t x, y;
	uint32_t gamma_size;
	uint32_t mode_valid;
	struct gsg_modeinfo mode;
};

struct gsg_encoder
{
	uint32_t encoder_id, encoder_type, crtc_id, possible_crtcs, possible_clones;
};

struct gsg_connector
{
	uint64_t encoders_ptr, modes_ptr, props_ptr, prop_values_ptr;
	uint32_t count_modes, count_props, count_encoders;
	uint32_t encoder_id, connector_id;
	uint32_t connector_type, connector_type_id;
	uint32_t connection;
	uint32_t mm_width, mm_height, subpixel, pad;
};

struct gsg_fb_cmd { uint32_t fb_id, width, height, pitch, bpp, depth, handle; };
struct gsg_page_flip { uint32_t crtc_id, fb_id, flags, reserved; uint64_t user_data; };
struct gsg_create_dumb { uint32_t height, width, bpp, flags; uint32_t handle, pitch; uint64_t size; };
struct gsg_map_dumb { uint32_t handle, pad; uint64_t offset; };
struct gsg_destroy_dumb { uint32_t handle; };
struct gsg_event { uint32_t type, length; };

#define GSG_IOCTL_GETRESOURCES _IOWR('d', 0xA0, struct gsg_card_res)
#define GSG_IOCTL_GETCRTC      _IOWR('d', 0xA1, struct gsg_crtc)
#define GSG_IOCTL_SETCRTC      _IOWR('d', 0xA2, struct gsg_crtc)
#define GSG_IOCTL_GETENCODER   _IOWR('d', 0xA6, struct gsg_encoder)
#define GSG_IOCTL_GETCONNECTOR _IOWR('d', 0xA7, struct gsg_connector)
#define GSG_IOCTL_ADDFB        _IOWR('d', 0xAE, struct gsg_fb_cmd)
#define GSG_IOCTL_RMFB         _IOWR('d', 0xAF, uint32_t)
#define GSG_IOCTL_PAGE_FLIP    _IOWR('d', 0xB0, struct gsg_page_flip)
#define GSG_IOCTL_CREATE_DUMB  _IOWR('d', 0xB2, struct gsg_create_dumb)
#define GSG_IOCTL_MAP_DUMB     _IOWR('d', 0xB3, struct gsg_map_dumb)
#define GSG_IOCTL_DESTROY_DUMB _IOWR('d', 0xB4, struct gsg_destroy_dumb)

#define GSG_EVENT_FLIP_COMPLETE 0x02
#define GSG_PAGE_FLIP_EVENT     0x01
#define GSG_MODE_CONNECTED      1
#define GSG_MODE_TYPE_PREFERRED 8
#define GSG_CONNECTOR_DP        10
#define GSG_CONNECTOR_HDMIA     11

static struct
{
	int fd; /* borrowed from SDL, never closed here */
	qboolean active;
	qboolean flip_pending;
	uint32_t crtc_id, connector_id;
	struct gsg_modeinfo mode;
	struct gsg_crtc saved_crtc;
	struct
	{
		uint32_t handle, fb_id, pitch;
		uint64_t size;
		void *map;
	} bufs[2];
	int back;

	/* Scaling state, rebuilt when the source size changes. */
	int src_w, src_h;
	int dst_x, dst_y, dst_w, dst_h;
	int *xmap, *ymap;
	uint16_t *rowbuf;
} drm = { .fd = -1 };

static void
GSGDRM_WaitFlip(void)
{
	struct pollfd pfd;

	if (!drm.flip_pending)
	{
		return;
	}

	pfd.fd = drm.fd;
	pfd.events = POLLIN;
	pfd.revents = 0;

	if (poll(&pfd, 1, 100) > 0)
	{
		char evbuf[256];
		ssize_t n = read(drm.fd, evbuf, sizeof(evbuf));
		ssize_t off = 0;

		while (n > 0 && off + (ssize_t)sizeof(struct gsg_event) <= n)
		{
			const struct gsg_event *ev = (const struct gsg_event *)(evbuf + off);

			if (ev->type == GSG_EVENT_FLIP_COMPLETE)
			{
				drm.flip_pending = false;
			}

			if (ev->length < sizeof(struct gsg_event))
			{
				break;
			}

			off += ev->length;
		}
	}

	if (drm.flip_pending)
	{
		static qboolean warned;

		if (!warned)
		{
			warned = true;
			Com_Printf("GameStation: DRM page flip event timed out, continuing unsynchronized.\n");
		}

		drm.flip_pending = false;
	}
}

static void
GSGDRM_FreeBuffers(void)
{
	int i;

	for (i = 0; i < 2; i++)
	{
		if (drm.bufs[i].fb_id)
		{
			ioctl(drm.fd, GSG_IOCTL_RMFB, &drm.bufs[i].fb_id);
		}

		if (drm.bufs[i].map)
		{
			munmap(drm.bufs[i].map, drm.bufs[i].size);
		}

		if (drm.bufs[i].handle)
		{
			struct gsg_destroy_dumb destroy = { drm.bufs[i].handle };
			ioctl(drm.fd, GSG_IOCTL_DESTROY_DUMB, &destroy);
		}

		memset(&drm.bufs[i], 0, sizeof(drm.bufs[i]));
	}
}

void
GSGDRM_Shutdown(void)
{
	if (drm.active)
	{
		GSGDRM_WaitFlip();

		/* Hand the CRTC back the way we found it. */
		if (drm.saved_crtc.mode_valid)
		{
			struct gsg_crtc restore = drm.saved_crtc;

			restore.set_connectors_ptr = (uintptr_t)&drm.connector_id;
			restore.count_connectors = 1;
			ioctl(drm.fd, GSG_IOCTL_SETCRTC, &restore);
		}

		GSGDRM_FreeBuffers();
	}

	free(drm.xmap);
	free(drm.ymap);
	free(drm.rowbuf);

	memset(&drm, 0, sizeof(drm));
	drm.fd = -1;
}

/*
 * Picks a connected connector, its preferred mode and a CRTC for it.
 * An external display (HDMI/DP) wins over the internal panel.
 */
static qboolean
GSGDRM_FindOutput(const struct gsg_card_res *res, const uint32_t *crtcs,
		const uint32_t *connectors)
{
	qboolean found_external = false;
	uint32_t i;

	drm.connector_id = 0;

	for (i = 0; i < res->count_connectors; i++)
	{
		struct gsg_connector conn;
		struct gsg_modeinfo *modes;
		uint32_t *encoders;
		struct gsg_modeinfo mode;
		uint32_t encoder_ids[9];
		uint32_t num_encoders = 0;
		uint32_t crtc = 0;
		uint32_t m, e;
		qboolean external;

		memset(&conn, 0, sizeof(conn));
		conn.connector_id = connectors[i];

		if (ioctl(drm.fd, GSG_IOCTL_GETCONNECTOR, &conn) < 0)
		{
			continue;
		}

		if (conn.connection != GSG_MODE_CONNECTED || conn.count_modes == 0)
		{
			continue;
		}

		modes = calloc(conn.count_modes, sizeof(*modes));
		encoders = calloc(conn.count_encoders ? conn.count_encoders : 1, sizeof(*encoders));

		if (!modes || !encoders)
		{
			free(modes);
			free(encoders);
			continue;
		}

		conn.modes_ptr = (uintptr_t)modes;
		conn.encoders_ptr = (uintptr_t)encoders;
		/* Don't ask for properties. */
		conn.count_props = 0;
		conn.props_ptr = 0;
		conn.prop_values_ptr = 0;

		if (ioctl(drm.fd, GSG_IOCTL_GETCONNECTOR, &conn) < 0)
		{
			free(modes);
			free(encoders);
			continue;
		}

		mode = modes[0];

		for (m = 0; m < conn.count_modes; m++)
		{
			if (modes[m].type & GSG_MODE_TYPE_PREFERRED)
			{
				mode = modes[m];
				break;
			}
		}

		/* The bound encoder first, then every possible one. */
		if (conn.encoder_id)
		{
			encoder_ids[num_encoders++] = conn.encoder_id;
		}

		for (e = 0; e < conn.count_encoders && num_encoders < 9; e++)
		{
			encoder_ids[num_encoders++] = encoders[e];
		}

		free(modes);
		free(encoders);

		for (e = 0; e < num_encoders && !crtc; e++)
		{
			struct gsg_encoder enc;

			memset(&enc, 0, sizeof(enc));
			enc.encoder_id = encoder_ids[e];

			if (ioctl(drm.fd, GSG_IOCTL_GETENCODER, &enc) < 0)
			{
				continue;
			}

			if (enc.crtc_id)
			{
				crtc = enc.crtc_id;
			}
			else
			{
				uint32_t c;

				for (c = 0; c < res->count_crtcs; c++)
				{
					if (enc.possible_crtcs & (1u << c))
					{
						crtc = crtcs[c];
						break;
					}
				}
			}
		}

		if (!crtc)
		{
			continue;
		}

		external = conn.connector_type == GSG_CONNECTOR_DP ||
				conn.connector_type == GSG_CONNECTOR_HDMIA;

		if (!drm.connector_id || (external && !found_external))
		{
			drm.connector_id = conn.connector_id;
			drm.crtc_id = crtc;
			drm.mode = mode;
			found_external = external;
		}
	}

	return drm.connector_id != 0;
}

static qboolean
GSGDRM_CreateBuffers(void)
{
	int i;

	for (i = 0; i < 2; i++)
	{
		struct gsg_create_dumb create;
		struct gsg_fb_cmd fb;
		struct gsg_map_dumb map;

		/* RGB565 halves the traffic into the framebuffer memory. */
		memset(&create, 0, sizeof(create));
		create.height = drm.mode.vdisplay;
		create.width = drm.mode.hdisplay;
		create.bpp = 16;

		if (ioctl(drm.fd, GSG_IOCTL_CREATE_DUMB, &create) < 0)
		{
			return false;
		}

		drm.bufs[i].handle = create.handle;
		drm.bufs[i].pitch = create.pitch;
		drm.bufs[i].size = create.size;

		if (create.pitch < (uint32_t)drm.mode.hdisplay * sizeof(uint16_t))
		{
			return false;
		}

		memset(&fb, 0, sizeof(fb));
		fb.width = drm.mode.hdisplay;
		fb.height = drm.mode.vdisplay;
		fb.pitch = create.pitch;
		fb.bpp = 16;
		fb.depth = 16;
		fb.handle = create.handle;

		if (ioctl(drm.fd, GSG_IOCTL_ADDFB, &fb) < 0)
		{
			return false;
		}

		drm.bufs[i].fb_id = fb.fb_id;

		memset(&map, 0, sizeof(map));
		map.handle = create.handle;

		if (ioctl(drm.fd, GSG_IOCTL_MAP_DUMB, &map) < 0)
		{
			return false;
		}

		drm.bufs[i].map = mmap(NULL, create.size, PROT_READ | PROT_WRITE,
				MAP_SHARED, drm.fd, (off_t)map.offset);

		if (drm.bufs[i].map == MAP_FAILED)
		{
			drm.bufs[i].map = NULL;
			return false;
		}

		memset(drm.bufs[i].map, 0, create.size);
	}

	return true;
}

/*
 * Finds the output to use through drm.fd (sets connector, crtc and mode).
 */
static qboolean
GSGDRM_QueryOutput(void)
{
	struct gsg_card_res res;
	uint32_t *crtcs, *connectors;
	qboolean found;

	memset(&res, 0, sizeof(res));

	if (ioctl(drm.fd, GSG_IOCTL_GETRESOURCES, &res) < 0 ||
			!res.count_connectors || !res.count_crtcs)
	{
		Com_Printf("GameStation: DRM GETRESOURCES failed: %s\n", strerror(errno));
		return false;
	}

	crtcs = calloc(res.count_crtcs, sizeof(*crtcs));
	connectors = calloc(res.count_connectors, sizeof(*connectors));

	if (!crtcs || !connectors)
	{
		free(crtcs);
		free(connectors);
		return false;
	}

	res.crtc_id_ptr = (uintptr_t)crtcs;
	res.connector_id_ptr = (uintptr_t)connectors;
	/* Counts without a matching array make the kernel write to NULL. */
	res.count_fbs = 0;
	res.count_encoders = 0;

	if (ioctl(drm.fd, GSG_IOCTL_GETRESOURCES, &res) < 0)
	{
		Com_Printf("GameStation: DRM GETRESOURCES fetch failed: %s\n", strerror(errno));
		free(crtcs);
		free(connectors);
		return false;
	}

	found = GSGDRM_FindOutput(&res, crtcs, connectors);
	free(crtcs);
	free(connectors);

	return found;
}

/*
 * Reports the mode of the display the presenter will use, before the SDL
 * window exists. SDL only knows the internal panel, so "native" resolution
 * has to come from here. Uses a separate read-only query on the DRM node.
 */
int
GSGDRM_GetOutputSize(int *width, int *height)
{
	static const char *const nodes[] = {
		"/dev/dri/card0", "/dev/dri/card1", "/dev/dri/card2"
	};
	size_t i;

	if (getenv("Q2_GSG_NO_DIRECT_DRM"))
	{
		return 0;
	}

	if (drm.active)
	{
		*width = drm.mode.hdisplay;
		*height = drm.mode.vdisplay;
		return 1;
	}

	for (i = 0; i < sizeof(nodes) / sizeof(nodes[0]); i++)
	{
		int fd = open(nodes[i], O_RDWR | O_CLOEXEC);
		qboolean found;

		if (fd < 0)
		{
			continue;
		}

		drm.fd = fd;
		found = GSGDRM_QueryOutput();
		close(fd);

		if (found)
		{
			*width = drm.mode.hdisplay;
			*height = drm.mode.vdisplay;
			memset(&drm, 0, sizeof(drm));
			drm.fd = -1;
			Com_Printf("GameStation: native output %dx%d.\n", *width, *height);
			return 1;
		}

		memset(&drm, 0, sizeof(drm));
		drm.fd = -1;
	}

	return 0;
}

int
GSGDRM_Init(SDL_Window *window)
{
	SDL_SysWMinfo wminfo;
	struct gsg_crtc set;

	if (drm.active)
	{
		GSGDRM_Shutdown();
	}

	if (getenv("Q2_GSG_NO_DIRECT_DRM"))
	{
		Com_Printf("GameStation: direct DRM disabled by Q2_GSG_NO_DIRECT_DRM.\n");
		return 0;
	}

	SDL_VERSION(&wminfo.version);

	if (!SDL_GetWindowWMInfo(window, &wminfo) ||
			wminfo.subsystem != SDL_SYSWM_KMSDRM)
	{
		Com_Printf("GameStation: direct DRM unavailable, not a KMSDRM window.\n");
		return 0;
	}

	drm.fd = wminfo.info.kmsdrm.drm_fd;

	if (!GSGDRM_QueryOutput())
	{
		Com_Printf("GameStation: direct DRM found no connected display.\n");
		goto fail;
	}

	Com_Printf("GameStation: DRM fd %d, connector %u, crtc %u, mode %ux%u@%u.\n",
			drm.fd, drm.connector_id, drm.crtc_id, drm.mode.hdisplay,
			drm.mode.vdisplay, drm.mode.vrefresh);

	memset(&drm.saved_crtc, 0, sizeof(drm.saved_crtc));
	drm.saved_crtc.crtc_id = drm.crtc_id;

	if (ioctl(drm.fd, GSG_IOCTL_GETCRTC, &drm.saved_crtc) < 0)
	{
		memset(&drm.saved_crtc, 0, sizeof(drm.saved_crtc));
	}

	Com_Printf("GameStation: DRM creating dumb buffers.\n");

	if (!GSGDRM_CreateBuffers())
	{
		Com_Printf("GameStation: DRM buffer setup failed: %s\n", strerror(errno));
		goto fail_buffers;
	}

	Com_Printf("GameStation: DRM setting CRTC.\n");

	memset(&set, 0, sizeof(set));
	set.crtc_id = drm.crtc_id;
	set.fb_id = drm.bufs[0].fb_id;
	set.set_connectors_ptr = (uintptr_t)&drm.connector_id;
	set.count_connectors = 1;
	set.mode_valid = 1;
	set.mode = drm.mode;

	if (ioctl(drm.fd, GSG_IOCTL_SETCRTC, &set) < 0)
	{
		Com_Printf("GameStation: DRM SETCRTC failed: %s\n", strerror(errno));
		goto fail_buffers;
	}

	drm.back = 1;
	drm.flip_pending = false;
	drm.active = true;

	Com_Printf("GameStation: direct DRM presenter on connector %u, crtc %u, %ux%u@%u.\n",
			drm.connector_id, drm.crtc_id, drm.mode.hdisplay,
			drm.mode.vdisplay, drm.mode.vrefresh);

	return 1;

fail_buffers:
	GSGDRM_FreeBuffers();
fail:
	memset(&drm, 0, sizeof(drm));
	drm.fd = -1;
	return 0;
}

/*
 * Fits the source into the display, keeping the aspect ratio unless
 * Q2_GSG_STRETCH is set. Pillarbox/letterbox areas stay black because the
 * dumb buffers were cleared and only the destination rectangle is written.
 */
static qboolean
GSGDRM_SetupScale(int width, int height)
{
	int mw = drm.mode.hdisplay;
	int mh = drm.mode.vdisplay;
	int i;

	free(drm.xmap);
	free(drm.ymap);
	free(drm.rowbuf);
	drm.xmap = drm.ymap = NULL;
	drm.rowbuf = NULL;

	drm.src_w = width;
	drm.src_h = height;

	if (getenv("Q2_GSG_STRETCH"))
	{
		drm.dst_w = mw;
		drm.dst_h = mh;
	}
	else if ((long long)width * mh > (long long)height * mw)
	{
		drm.dst_w = mw;
		drm.dst_h = (int)((long long)height * mw / width);
	}
	else
	{
		drm.dst_h = mh;
		drm.dst_w = (int)((long long)width * mh / height);
	}

	if (drm.dst_w < 1)
	{
		drm.dst_w = 1;
	}

	if (drm.dst_h < 1)
	{
		drm.dst_h = 1;
	}

	drm.dst_x = (mw - drm.dst_w) / 2;
	drm.dst_y = (mh - drm.dst_h) / 2;

	drm.xmap = malloc(drm.dst_w * sizeof(int));
	drm.ymap = malloc(drm.dst_h * sizeof(int));
	drm.rowbuf = malloc(drm.dst_w * sizeof(uint16_t));

	if (!drm.xmap || !drm.ymap || !drm.rowbuf)
	{
		free(drm.xmap);
		free(drm.ymap);
		free(drm.rowbuf);
		drm.xmap = drm.ymap = NULL;
		drm.rowbuf = NULL;
		drm.src_w = drm.src_h = 0;
		return false;
	}

	for (i = 0; i < drm.dst_w; i++)
	{
		drm.xmap[i] = (int)((long long)i * width / drm.dst_w);
	}

	for (i = 0; i < drm.dst_h; i++)
	{
		drm.ymap[i] = (int)((long long)i * height / drm.dst_h);
	}

	return true;
}

void
GSGDRM_Present(const uint16_t *frame, int width, int height)
{
	struct gsg_page_flip flip;
	byte *dst;
	int prev_sy = -1;
	int y, x;

	if (!drm.active || width <= 0 || height <= 0)
	{
		return;
	}

	if (width != drm.src_w || height != drm.src_h)
	{
		if (!GSGDRM_SetupScale(width, height))
		{
			return;
		}

		Com_Printf("GameStation: DRM scaling %dx%d -> %dx%d at %d,%d.\n",
				width, height, drm.dst_w, drm.dst_h, drm.dst_x, drm.dst_y);
	}

	/* Never write to a buffer that is still being scanned out. */
	GSGDRM_WaitFlip();

	dst = (byte *)drm.bufs[drm.back].map +
		(size_t)drm.dst_y * drm.bufs[drm.back].pitch +
		(size_t)drm.dst_x * sizeof(uint16_t);

	for (y = 0; y < drm.dst_h; y++)
	{
		int sy = drm.ymap[y];

		/* Scale each distinct source row once into cached memory and
		   copy it, the framebuffer itself is never read back. */
		if (sy != prev_sy)
		{
			const uint16_t *src = frame + (size_t)sy * width;

			for (x = 0; x < drm.dst_w; x++)
			{
				drm.rowbuf[x] = src[drm.xmap[x]];
			}

			prev_sy = sy;
		}

		memcpy(dst, drm.rowbuf, drm.dst_w * sizeof(uint16_t));
		dst += drm.bufs[drm.back].pitch;
	}

	memset(&flip, 0, sizeof(flip));
	flip.crtc_id = drm.crtc_id;
	flip.fb_id = drm.bufs[drm.back].fb_id;
	flip.flags = GSG_PAGE_FLIP_EVENT;

	if (ioctl(drm.fd, GSG_IOCTL_PAGE_FLIP, &flip) == 0)
	{
		static qboolean first_flip = true;

		if (first_flip)
		{
			first_flip = false;
			Com_Printf("GameStation: DRM first page flip ok.\n");
		}

		drm.flip_pending = true;
		drm.back ^= 1;
	}
	else
	{
		static qboolean warned;

		if (!warned)
		{
			warned = true;
			Com_Printf("GameStation: DRM page flip failed: %s\n", strerror(errno));
		}
	}
}

#endif /* YQ2_GAMESTATION_GO && !USE_SDL3 */
