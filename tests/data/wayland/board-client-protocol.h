
#ifndef SLASH_BOARD_CLIENT_PROTOCOL_H
#define SLASH_BOARD_CLIENT_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>
#include "wayland-client.h"

#ifdef  __cplusplus
extern "C" {
#endif

/**
 * @page page_slash_board The slash_board protocol
 * @section page_ifaces_slash_board Interfaces
 * - @subpage page_iface_slash_board - a board of tiles
 * - @subpage page_iface_slash_tile - 
 * @section page_copyright_slash_board Copyright
 * <pre>
 *
 * Copyright 2026 The SlashEngine Authors. Licensed under the Apache License, Version 2.0.
 * </pre>
 */
struct slash_board;
struct slash_tile;

extern const struct wl_interface slash_board_interface;
extern const struct wl_interface slash_tile_interface;

struct slash_board_listener {
	void (*ready)(void *data,
		      struct slash_board *slash_board,
		      uint32_t count);
};

static inline int
slash_board_add_listener(struct slash_board *slash_board,
			 const struct slash_board_listener *listener, void *data)
{
	return wl_proxy_add_listener((struct wl_proxy *) slash_board,
				     (void (**)(void)) listener, data);
}

#define SLASH_BOARD_MAKE_TILE 0

#define SLASH_BOARD_READY_SINCE_VERSION 2

#define SLASH_BOARD_MAKE_TILE_SINCE_VERSION 1

static inline void
slash_board_set_user_data(struct slash_board *slash_board, void *user_data)
{
	wl_proxy_set_user_data((struct wl_proxy *) slash_board, user_data);
}

static inline void *
slash_board_get_user_data(struct slash_board *slash_board)
{
	return wl_proxy_get_user_data((struct wl_proxy *) slash_board);
}

static inline uint32_t
slash_board_get_version(struct slash_board *slash_board)
{
	return wl_proxy_get_version((struct wl_proxy *) slash_board);
}

static inline void
slash_board_destroy(struct slash_board *slash_board)
{
	wl_proxy_destroy((struct wl_proxy *) slash_board);
}

static inline struct slash_tile *
slash_board_make_tile(struct slash_board *slash_board, int32_t x, const char *label)
{
	struct wl_proxy *id;

	id = wl_proxy_marshal_constructor((struct wl_proxy *) slash_board,
			 SLASH_BOARD_MAKE_TILE, &slash_tile_interface, NULL, x, label);

	return (struct slash_tile *) id;
}

#define SLASH_TILE_DESTROY 0


#define SLASH_TILE_DESTROY_SINCE_VERSION 1

static inline void
slash_tile_set_user_data(struct slash_tile *slash_tile, void *user_data)
{
	wl_proxy_set_user_data((struct wl_proxy *) slash_tile, user_data);
}

static inline void *
slash_tile_get_user_data(struct slash_tile *slash_tile)
{
	return wl_proxy_get_user_data((struct wl_proxy *) slash_tile);
}

static inline uint32_t
slash_tile_get_version(struct slash_tile *slash_tile)
{
	return wl_proxy_get_version((struct wl_proxy *) slash_tile);
}

static inline void
slash_tile_destroy(struct slash_tile *slash_tile)
{
	wl_proxy_marshal((struct wl_proxy *) slash_tile,
			 SLASH_TILE_DESTROY);

	wl_proxy_destroy((struct wl_proxy *) slash_tile);
}

#ifdef  __cplusplus
}
#endif

#endif
