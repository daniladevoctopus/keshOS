#include "harp_api.h"
#include "renderer.h"
#include <time.h>
#include <stdbool.h>
#include <ctype.h>
#include <dirent.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include "api.h"
#include "rencache.h"
#include <sys/wait.h>
extern harp_window_t *lite_window;

static harp_event_t pending_event;
static bool has_event;
static int mouse_x, mouse_y, last_x, last_y, last_button, click_count;
static double last_click;
static char pending_text;
static char *clipboard;

static double monotonic_time(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return now.tv_sec + now.tv_nsec / 1000000000.0;
}

static void sleep_for(double seconds) {
  if (!(seconds > 0)) return;
  if (seconds > 1.0) seconds = 1.0;
  struct timespec delay = {0, (long)(seconds * 1000000000.0)};
  if (delay.tv_nsec == 1000000000L) { delay.tv_sec = 1; delay.tv_nsec = 0; }
  nanosleep(&delay, NULL);
}

static const char *button_name(int code) {
  if (code == BTN_LEFT) return "left";
  if (code == BTN_MIDDLE) return "middle";
  if (code == BTN_RIGHT) return "right";
  return "?";
}

static const char *key_name(harp_event_t e, char key[2]) {
  switch (e.code) {
    case KEY_LEFTCTRL: return "left ctrl";
    case KEY_RIGHTCTRL: return "right ctrl";
    case KEY_LEFTALT: return "left alt";
    case KEY_RIGHTALT: return "right alt";
    case KEY_LEFTSHIFT: return "left shift";
    case KEY_RIGHTSHIFT: return "right shift";
    case KEY_LEFT: return "left";
    case KEY_RIGHT: return "right";
    case KEY_UP: return "up";
    case KEY_DOWN: return "down";
    case KEY_BACKSPACE: return "backspace";
    case KEY_DELETE: return "delete";
    case KEY_HOME: return "home";
    case KEY_END: return "end";
    case KEY_PAGEUP: return "pageup";
    case KEY_PAGEDOWN: return "pagedown";
    case KEY_ENTER: case KEY_KPENTER: return "return";
    case KEY_ESC: return "escape";
    case KEY_TAB: return "tab";
    case KEY_SPACE: return "space";
    case KEY_F3: return "f3";
    case KEY_F4: return "f4";
    case KEY_F11: return "f11";
    case KEY_SLASH: return "/";
  }
  if (e.code >= KEY_Q && e.code <= KEY_P) key[0] = "qwertyuiop"[e.code - KEY_Q];
  else if (e.code >= KEY_A && e.code <= KEY_L) key[0] = "asdfghjkl"[e.code - KEY_A];
  else if (e.code >= KEY_Z && e.code <= KEY_M) key[0] = "zxcvbnm"[e.code - KEY_Z];
  else if (e.key >= 33 && e.key <= 126) key[0] = (char)e.key;
  else return NULL;
  key[1] = 0;
  return key;
}

static int f_poll_event(lua_State *L) {
  while (waitpid(-1, NULL, WNOHANG) > 0) {}
  if (pending_text) {
    lua_pushstring(L, "textinput");
    lua_pushlstring(L, &pending_text, 1);
    pending_text = 0;
    return 2;
  }
  while (has_event || harp_poll_event(lite_window, &pending_event)) {
    harp_event_t e = pending_event;
    has_event = false;
    switch (e.type) {
      case HARP_EVENT_CLOSE_REQ:
        lua_pushstring(L, "quit");
        return 1;
      case HARP_EVENT_FOCUS:
      case HARP_EVENT_EXPOSE:
        rencache_invalidate();
        lua_pushstring(L, "exposed");
        return 1;
      case HARP_EVENT_BLUR:
        lua_pushstring(L, "focuslost");
        return 1;
      case HARP_EVENT_KEY: {
        char key[2];
        const char *name = key_name(e, key);
        if (e.value && !(e.modifiers & (HARP_MOD_CTRL | HARP_MOD_ALT)) &&
            e.key >= 32 && e.key <= 126)
          pending_text = (char)e.key;
        if (!name) {
          if (pending_text) return f_poll_event(L);
          continue;
        }
        lua_pushstring(L, e.value ? "keypressed" : "keyreleased");
        lua_pushstring(L, name);
        return 2;
      }
      case HARP_EVENT_MOUSE_BUTTON:
        lua_pushstring(L, e.value ? "mousepressed" : "mousereleased");
        lua_pushstring(L, button_name(e.code));
        lua_pushinteger(L, e.x);
        lua_pushinteger(L, e.y);
        if (!e.value) return 4;
        double now = monotonic_time();
        if (e.code != last_button || abs(last_x - e.x) > 4 || abs(last_y - e.y) > 4 ||
            now - last_click > 0.35 || click_count >= 3) click_count = 0;
        last_x = e.x;
        last_y = e.y;
        last_button = e.code;
        last_click = now;
        lua_pushinteger(L, ++click_count);
        return 5;
      case HARP_EVENT_MOUSE_MOVE:
        lua_pushstring(L, "mousemoved");
        lua_pushinteger(L, e.x);
        lua_pushinteger(L, e.y);
        lua_pushinteger(L, e.x - mouse_x);
        lua_pushinteger(L, e.y - mouse_y);
        mouse_x = e.x;
        mouse_y = e.y;
        return 5;
      case HARP_EVENT_MOUSE_WHEEL:
        lua_pushstring(L, "mousewheel");
        lua_pushinteger(L, e.value);
        return 2;
    }
  }
  return 0;
}

static int f_wait_event(lua_State *L) {
  double deadline = monotonic_time() + luaL_checknumber(L, 1);
  while (!has_event && !pending_text) {
    has_event = harp_poll_event(lite_window, &pending_event);
    if (has_event || monotonic_time() >= deadline) break;
    sleep_for(0.005);
  }
  lua_pushboolean(L, has_event || pending_text);
  return 1;
}

static int f_set_cursor(lua_State *L) {
  (void)L;
  return 0;
}

static int f_set_window_title(lua_State *L) {
  char title[64];
  snprintf(title, sizeof(title), "Lite - %.55s", luaL_checkstring(L, 1));
  harp_retitle(lite_window, title);
  return 0;
}

static int f_set_window_mode(lua_State *L) {
  (void)L;
  return 0;
}

static int f_window_has_focus(lua_State *L) {
  lua_pushboolean(L, lite_window->focused);
  return 1;
}

static int f_show_confirm_dialog(lua_State *L) {
  const char *title = luaL_checkstring(L, 1);
  const char *message = luaL_checkstring(L, 2);
  bool confirm = false;
  int w = lite_window->w, h = lite_window->h;
  int panel_w = w > 560 ? 530 : w - 30;
  int x = (w - panel_w) / 2, y = (h - 146) / 2;
  RenRect full = {0, 0, w, h};
  RenRect cancel = {x + 18, y + 94, 136, 34};
  RenRect discard = {x + panel_w - 160, y + 94, 142, 34};
  RenColor base = {33, 32, 32, 255}, line = {68, 63, 60, 255};
  RenColor fg = {227, 235, 241, 255}, accent = {119, 179, 233, 255};
  RenFont *font = ren_load_font("/usr/share/lite/data/fonts/font.ttf", 14);
  if (!font) {
    lua_pushboolean(L, false);
    return 1;
  }
  ren_set_clip_rect(full);
  ren_draw_rect(full, (RenColor){0, 0, 0, 128});
  ren_draw_rect((RenRect){x - 1, y - 1, panel_w + 2, 148}, line);
  ren_draw_rect((RenRect){x, y, panel_w, 146}, base);
  ren_draw_text(font, title, x + 18, y + 15, accent);
  RenRect message_clip = {x + 18, y + 43, panel_w - 36, 42};
  ren_set_clip_rect(message_clip);
  const char *rest = message;
  for (int row = 0; *rest && row < 2; row++) {
    char text[160];
    size_t len = strlen(rest);
    if (len >= sizeof(text)) len = sizeof(text) - 1;
    memcpy(text, rest, len);
    text[len] = 0;
    while (len > 1 && ren_get_font_width(font, text) > message_clip.width)
      text[--len] = 0;
    if (rest[len] && row == 0) {
      char *space = strrchr(text, ' ');
      if (space && space > text) { len = (size_t)(space - text); *space = 0; }
    }
    ren_draw_text(font, text, message_clip.x, message_clip.y + row * 20, fg);
    rest += len;
    if (*rest == ' ') rest++;
  }
  ren_set_clip_rect(full);
  ren_draw_rect(cancel, line);
  ren_draw_rect(discard, (RenColor){58, 65, 98, 255});
  ren_draw_text(font, "Keep editing", cancel.x + 14, cancel.y + 9, fg);
  ren_draw_text(font, "Discard changes", discard.x + 14, discard.y + 9, fg);
  ren_update_rects(&full, 1);
  ren_free_font(font);
  for (;;) {
    harp_event_t event;
    if (!harp_poll_event(lite_window, &event)) {
      sleep_for(0.008);
      continue;
    }
    if (event.type == HARP_EVENT_CLOSE_REQ ||
        (event.type == HARP_EVENT_KEY && event.value && event.code == KEY_ESC)) break;
    if (event.type == HARP_EVENT_MOUSE_BUTTON && event.code == BTN_LEFT && event.value) {
      if (event.y < cancel.y || event.y >= cancel.y + cancel.height) continue;
      if (event.x >= discard.x && event.x < discard.x + discard.width) {
        confirm = true;
        break;
      }
      if (event.x >= cancel.x && event.x < cancel.x + cancel.width) break;
    }
  }
  pending_text = 0;
  rencache_invalidate();
  pending_event = (harp_event_t){.type = HARP_EVENT_EXPOSE};
  has_event = true;
  lua_pushboolean(L, confirm);
  return 1;
}

static int f_chdir(lua_State *L) {
  const char *path = luaL_checkstring(L, 1);
  int err = chdir(path);
  if (err) { luaL_error(L, "chdir() failed"); }
  return 0;
}


static int f_list_dir(lua_State *L) {
  const char *path = luaL_checkstring(L, 1);

  DIR *dir = opendir(path);
  if (!dir) {
    lua_pushnil(L);
    lua_pushstring(L, strerror(errno));
    return 2;
  }

  lua_newtable(L);
  int i = 1;
  struct dirent *entry;
  while ( (entry = readdir(dir)) ) {
    if (strcmp(entry->d_name, "." ) == 0) { continue; }
    if (strcmp(entry->d_name, "..") == 0) { continue; }
    lua_pushstring(L, entry->d_name);
    lua_rawseti(L, -2, i);
    i++;
  }

  closedir(dir);
  return 1;
}


static int f_absolute_path(lua_State *L) {
  const char *path = luaL_checkstring(L, 1);
  char *res = realpath(path, NULL);
  if (!res) { return 0; }
  lua_pushstring(L, res);
  free(res);
  return 1;
}


static int f_get_file_info(lua_State *L) {
  const char *path = luaL_checkstring(L, 1);

  struct stat s;
  int err = stat(path, &s);
  if (err < 0) {
    lua_pushnil(L);
    lua_pushstring(L, strerror(errno));
    return 2;
  }

  lua_newtable(L);
  lua_pushnumber(L, s.st_mtime);
  lua_setfield(L, -2, "modified");

  lua_pushnumber(L, s.st_size);
  lua_setfield(L, -2, "size");

  if (S_ISREG(s.st_mode)) {
    lua_pushstring(L, "file");
  } else if (S_ISDIR(s.st_mode)) {
    lua_pushstring(L, "dir");
  } else {
    lua_pushnil(L);
  }
  lua_setfield(L, -2, "type");

  return 1;
}


static int f_get_clipboard(lua_State *L) {
  if (!clipboard) return 0;
  lua_pushstring(L, clipboard);
  return 1;
}

static int f_set_clipboard(lua_State *L) {
  char *text = strdup(luaL_checkstring(L, 1));
  if (!text) return luaL_error(L, "clipboard allocation failed");
  free(clipboard);
  clipboard = text;
  return 0;
}

static int f_get_time(lua_State *L) {
  lua_pushnumber(L, monotonic_time());
  return 1;
}

static int f_sleep(lua_State *L) {
  sleep_for(luaL_checknumber(L, 1));
  return 0;
}

static int f_exec(lua_State *L) {
  const char *cmd = luaL_checkstring(L, 1);
  char *args[] = {"/bin/ash", "-c", (char *)cmd, NULL};
  if (zen_spawn(args[0], args) < 0)
    return luaL_error(L, "could not launch command");
  return 0;
}

static int f_fuzzy_match(lua_State *L) {
  const char *str = luaL_checkstring(L, 1);
  const char *ptn = luaL_checkstring(L, 2);
  int score = 0;
  int run = 0;

  while (*str && *ptn) {
    while (*str == ' ') { str++; }
    while (*ptn == ' ') { ptn++; }
    if (tolower(*str) == tolower(*ptn)) {
      score += run * 10 - (*str != *ptn);
      run++;
      ptn++;
    } else {
      score -= 10;
      run = 0;
    }
    str++;
  }
  if (*ptn) { return 0; }

  lua_pushnumber(L, score - (int) strlen(str));
  return 1;
}


static const luaL_Reg lib[] = {
  { "poll_event",          f_poll_event          },
  { "wait_event",          f_wait_event          },
  { "set_cursor",          f_set_cursor          },
  { "set_window_title",    f_set_window_title    },
  { "set_window_mode",     f_set_window_mode     },
  { "window_has_focus",    f_window_has_focus    },
  { "show_confirm_dialog", f_show_confirm_dialog },
  { "chdir",               f_chdir               },
  { "list_dir",            f_list_dir            },
  { "absolute_path",       f_absolute_path       },
  { "get_file_info",       f_get_file_info       },
  { "get_clipboard",       f_get_clipboard       },
  { "set_clipboard",       f_set_clipboard       },
  { "get_time",            f_get_time            },
  { "sleep",               f_sleep               },
  { "exec",                f_exec                },
  { "fuzzy_match",         f_fuzzy_match         },
  { NULL, NULL }
};


int luaopen_system(lua_State *L) {
  luaL_newlib(L, lib);
  return 1;
}
