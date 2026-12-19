
/*
 * Copyright 2026 The SlashEngine Authors. Licensed under the Apache License, Version 2.0.
 */

#include <stdlib.h>
#include <stdint.h>
#include "wayland-util.h"

#ifndef __has_attribute
# define __has_attribute(x) 0
#endif

#if (__has_attribute(visibility) || defined(__GNUC__) && __GNUC__ >= 4)
#define WL_PRIVATE __attribute__ ((visibility("hidden")))
#else
#define WL_PRIVATE
#endif

extern const struct wl_interface slash_tile_interface;

static const struct wl_interface *slash_board_types[] = {
	NULL,
	&slash_tile_interface,
	NULL,
	NULL,
};

static const struct wl_message slash_board_requests[] = {
	{ "make_tile", "ni?s", slash_board_types + 1 },
};

static const struct wl_message slash_board_events[] = {
	{ "ready", "2u", slash_board_types + 0 },
};

WL_PRIVATE const struct wl_interface slash_board_interface = {
	"slash_board", 2,
	1, slash_board_requests,
	1, slash_board_events,
};

static const struct wl_message slash_tile_requests[] = {
	{ "destroy", "", slash_board_types + 0 },
};

WL_PRIVATE const struct wl_interface slash_tile_interface = {
	"slash_tile", 1,
	1, slash_tile_requests,
	0, NULL,
};

