/*
 * keshOS — Cookie
 * ──────────────────────────────────────────────
 * Author: Danila_Dev13
 * Email: dansensey13@gmail.com
 * Contact: daniladev13@gmail.com
 *
 * Copyright (c) 2026 SneakDeak Technologies
 * ──────────────────────────────────────────────
 */

#include <stdio.h>
#include <stdlib.h>

#include "api/api.h"
#include "renderer.h"

harp_window_t *lite_window;

int main(int argc, char **argv)
{
    fb_info_t display = {0};
    zen_fbinfo(&display);
    int w = display.width > 980 ? 920 : (int)display.width - 45;
    int h = display.height > 680 ? 568 : (int)display.height - 100;
    if (w < 300 || h < 200 || !harp_online()) return 1;
    lite_window = harp_open("Lite", 135, 52, w, h);
    if (!lite_window) return 1;
    if (!ren_init(lite_window)) {
        harp_close(lite_window);
        return 1;
    }
    lua_State *lua = luaL_newstate();
    int status = 1;
    if (lua) {
        luaL_openlibs(lua);
        api_load_libs(lua);
        lua_newtable(lua);
        for (int i = 0; i < argc; i++) {
            lua_pushstring(lua, argv[i]);
            lua_seti(lua, -2, i + 1);
        }
        lua_setglobal(lua, "ARGS");
        status = luaL_dostring(lua,
            "VERSION = '1.11'; PLATFORM = 'keshOS'; SCALE = 1; PATHSEP = '/';"
            "EXEFILE = '/bin/lite'; EXEDIR = '/usr/share/lite';"
            "package.path = EXEDIR .. '/data/?.lua;' .. EXEDIR .. '/data/?/init.lua;' .. package.path;"
            "local core = require 'core'; core.init(); core.run()");
        if (status) fprintf(stderr, "lite: %s\n", lua_tostring(lua, -1));
        lua_close(lua);
    }
    harp_close(lite_window);
    ren_shutdown();
    return status != LUA_OK;
}

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
