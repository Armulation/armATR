/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "atr.h"
#include "libretro.h"
#include "options.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The libretro core: one core for the four consoles, each game going to the console its file and
// folder name. The RetroPad is the console's controller; what it lacks (the 2600 and 5200 keypads)
// is on the keyboard too.

#ifndef ARMATR_VERSION
#define ARMATR_VERSION "0.1"
#endif

static retro_environment_t environ_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;
static retro_log_printf_t log_cb;

static const struct AtrCore* core;
static void* console;
static uint8_t* gameData;
static size_t gameSize;
static uint8_t* bios;
static size_t biosSize;
static char gameName[512];
static double lastFps;
static int lastWidth, lastHeight;
static double lastAspect;
static bool held[4][16];
// The console's switches a button flips (difficulty, colour), kept between frames
static uint32_t switches;
// Where each player's 2600 paddle is turned to
static int paddle[4];

static struct retro_core_option_v2_definition optionDefinitions[] = {
	{ "armatr_region", "Region", NULL, "The TV standard. Auto goes by the file's name and header, and on the 2600 by how many lines the game draws.",
		NULL, NULL, { { "auto", "Auto" }, { "ntsc", "NTSC" }, { "pal", "PAL" }, { "secam", "SECAM (2600)" }, { NULL, NULL } }, "auto" },
	{ "armatr_bios", "Use the BIOS", NULL, "Start 7800 and Lynx games through the console's own boot ROM from the system folder (7800 BIOS (U).rom, 7800 BIOS (E).rom, lynxboot.img) when it is there. The 5200 always needs 5200.rom.",
		NULL, NULL, { { "enabled", NULL }, { "disabled", NULL }, { NULL, NULL } }, "enabled" },
	{ "armatr_a26_left", "2600 left controller (restart)", NULL, "What is plugged into the 2600's left port. Auto goes by the game.",
		NULL, NULL, { { "auto", "Auto" }, { "joystick", "Joystick" }, { "paddles", "Paddles" }, { "keypad", "Keypad" }, { "driving", "Driving controller" }, { "genesis", "Genesis pad" }, { NULL, NULL } }, "auto" },
	{ "armatr_a26_right", "2600 right controller (restart)", NULL, "What is plugged into the 2600's right port. Auto goes by the game.",
		NULL, NULL, { { "auto", "Auto" }, { "joystick", "Joystick" }, { "paddles", "Paddles" }, { "keypad", "Keypad" }, { "driving", "Driving controller" }, { "genesis", "Genesis pad" }, { NULL, NULL } }, "auto" },
	{ "armatr_paddle", "2600 paddles", NULL, "Turning: the stick, D-pad and mouse turn the paddle while held or moved. Position: the stick's position is the knob's, end to end.",
		NULL, NULL, { { "relative", "Turning" }, { "absolute", "Position" }, { NULL, NULL } }, "relative" },
	{ "armatr_a52_chips", "5200 16K cartridge (restart)", NULL, "A 16K 5200 game is one chip or two 8K chips. Auto tells by its code.",
		NULL, NULL, { { "auto", "Auto" }, { "1", "One 16K chip" }, { "2", "Two 8K chips" }, { NULL, NULL } }, "auto" },
	{ NULL, NULL, NULL, NULL, NULL, NULL, { { NULL, NULL } }, NULL },
};
static struct retro_core_options_v2 options = { NULL, optionDefinitions };

// The consoles ask for their options by their own names; "auto" is no value
static const char* coreOption(const char* key) {
	char name[64];
	snprintf(name, sizeof(name), "armatr_%s", key);
	const char* value = optionValue(environ_cb, name);
	return value && strcmp(value, "auto") ? value : NULL;
}

void retro_set_environment(retro_environment_t cb) {
	environ_cb = cb;
	struct retro_log_callback log;
	if (cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log)) {
		log_cb = log.log;
	}
	bool noGame = false;
	cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &noGame);
	optionsGive(cb, &options);
}

void retro_set_video_refresh(retro_video_refresh_t cb) {
	video_cb = cb;
}

void retro_set_audio_sample(retro_audio_sample_t cb) {
}

void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) {
	audio_batch_cb = cb;
}

void retro_set_input_poll(retro_input_poll_t cb) {
	input_poll_cb = cb;
}

void retro_set_input_state(retro_input_state_t cb) {
	input_state_cb = cb;
}

void retro_init(void) {
}

void retro_deinit(void) {
}

unsigned retro_api_version(void) {
	return RETRO_API_VERSION;
}

void retro_get_system_info(struct retro_system_info* info) {
	memset(info, 0, sizeof(*info));
	info->library_name = "armATR";
	info->library_version = ARMATR_VERSION;
	info->valid_extensions = "a26|bin|a52|a78|lnx|lyx|o|bll";
	info->need_fullpath = false;
	info->block_extract = false;
}

static void currentVideo(struct AtrVideo* v) {
	memset(v, 0, sizeof(*v));
	core->video(console, v);
	if (!v->pixels || v->width <= 0 || v->height <= 0) {
		v->width = core->system == ATR_LYNX ? 160 : core->system == ATR_7800 ? 320 : core->system == ATR_5200 ? 384 : 160;
		v->height = core->system == ATR_LYNX ? 102 : 240;
		v->aspect = 4.0 / 3.0;
	}
}

static void geometry(struct retro_game_geometry* g, const struct AtrVideo* v) {
	g->base_width = v->width;
	g->base_height = v->height;
	g->max_width = 384;
	g->max_height = 400;
	g->aspect_ratio = (float) v->aspect;
}

void retro_get_system_av_info(struct retro_system_av_info* info) {
	memset(info, 0, sizeof(*info));
	struct AtrVideo v;
	currentVideo(&v);
	geometry(&info->geometry, &v);
	info->timing.fps = core->fps(console);
	info->timing.sample_rate = ATR_SAMPLE_RATE;
	lastFps = info->timing.fps;
	lastWidth = v.width;
	lastHeight = v.height;
	lastAspect = v.aspect;
}

void retro_set_controller_port_device(unsigned port, unsigned device) {
}

void retro_reset(void) {
	if (console) {
		core->reset(console, true);
	}
}

// The game's name without its folder or archive: RetroArch names a file in an archive "a.zip#b.bin"
static void baseName(const char* path, char* out, size_t size) {
	const char* hash = strrchr(path, '#');
	const char* from = hash ? hash + 1 : path;
	const char* slash = strrchr(from, '/');
	const char* back = strrchr(from, '\\');
	if (back && (!slash || back > slash)) {
		slash = back;
	}
	snprintf(out, size, "%s", slash ? slash + 1 : from);
}

static bool pathHas(const char* path, const char* word) {
	for (const char* p = path; *p; p++) {
		size_t i = 0;
		while (word[i] && tolower((unsigned char) p[i]) == word[i]) {
			i++;
		}
		if (!word[i]) {
			return true;
		}
	}
	return false;
}

// The console for a game: the folder it is in says it best (a bare .bin is a 2600 or a 7800 game),
// then what atrCoreFor finds in the file
static const struct AtrCore* coreFor(const char* path, const uint8_t* data, size_t size, const char* name) {
	char folder[1024] = "";
	const char* hash = strrchr(path, '#');
	size_t length = hash ? (size_t) (hash - path) : strlen(path);
	snprintf(folder, sizeof(folder), "%.*s", (int) length, path);
	char* slash = strrchr(folder, '/');
	if (slash) {
		*slash = 0;
	}
	const struct AtrCore* found = atrCoreFor(data, size, name);
	if (found == &a26Core || !found) {
		if (pathHas(folder, "7800")) {
			return &a78Core;
		}
		if (pathHas(folder, "5200")) {
			return &a52Core;
		}
		if (pathHas(folder, "lynx")) {
			return &lynxCore;
		}
	}
	return found;
}

static uint8_t* readFile(const char* path, size_t* size) {
	FILE* f = fopen(path, "rb");
	if (!f) {
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	long length = ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t* data = length > 0 ? malloc(length) : NULL;
	if (data && fread(data, 1, length, f) != (size_t) length) {
		free(data);
		data = NULL;
	}
	fclose(f);
	*size = data ? (size_t) length : 0;
	return data;
}

static void message(const char* text) {
	struct retro_message m = { text, 180 };
	environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE, &m);
}

static void loadBios(enum AtrRegion region) {
	free(bios);
	bios = NULL;
	biosSize = 0;
	const char* names[3] = { NULL, NULL, NULL };
	if (core->system == ATR_5200) {
		names[0] = "5200.rom";
	} else if (core->system == ATR_7800 && !optionIs(environ_cb, "armatr_bios", "disabled")) {
		bool pal = region == ATR_REGION_PAL || (region == ATR_REGION_AUTO && (pathHas(gameName, "(europe")
			|| pathHas(gameName, "(pal") || pathHas(gameName, "(france") || pathHas(gameName, "(germany")));
		names[0] = pal ? "7800 BIOS (E).rom" : "7800 BIOS (U).rom";
		names[1] = pal ? "7800 BIOS (U).rom" : NULL;
	} else if (core->system == ATR_LYNX && !optionIs(environ_cb, "armatr_bios", "disabled")) {
		names[0] = "lynxboot.img";
	}
	const char* dir = NULL;
	if (!names[0] || !environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &dir) || !dir) {
		return;
	}
	for (int i = 0; names[i] && !bios; i++) {
		char path[1024];
		snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
		bios = readFile(path, &biosSize);
	}
	if (!bios && core->system == ATR_5200) {
		message("armATR: 5200.rom isn't in the system folder; games may not start");
	}
}

static void describeInput(void) {
#define D(port, id, text) { port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_##id, text }
#define PAD(port) D(port, UP, "Up"), D(port, DOWN, "Down"), D(port, LEFT, "Left"), D(port, RIGHT, "Right")
	static const struct retro_input_descriptor a26[] = {
		PAD(0), D(0, B, "Fire"), D(0, A, "Second button (Genesis pad)"), D(0, START, "Reset"), D(0, SELECT, "Select"),
		D(0, L, "Left difficulty A/B"), D(0, R, "Right difficulty A/B"), D(0, L2, "Colour / B&W"),
		{ 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, "Paddle / wheel" },
		PAD(1), D(1, B, "Fire"), D(1, A, "Second button (Genesis pad)"),
		{ 1, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, "Paddle / wheel" },
		D(2, B, "Fire (paddle)"), { 2, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, "Paddle" },
		D(3, B, "Fire (paddle)"), { 3, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, "Paddle" },
		{ 0, 0, 0, 0, NULL },
	};
#define A52(port) PAD(port), D(port, B, "Bottom fire"), D(port, A, "Top fire"), D(port, START, "Start"), \
	D(port, SELECT, "Pause"), D(port, R3, "Reset"), D(port, X, "*"), D(port, Y, "#"), D(port, L, "1"), \
	D(port, R, "2"), D(port, L2, "3"), D(port, R2, "0"), \
	{ port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, "Stick X" }, \
	{ port, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y, "Stick Y" }
	static const struct retro_input_descriptor a52[] = { A52(0), A52(1), A52(2), A52(3), { 0, 0, 0, 0, NULL } };
	static const struct retro_input_descriptor a78[] = {
		PAD(0), D(0, B, "Left button"), D(0, A, "Right button"), D(0, START, "Reset"), D(0, SELECT, "Select"),
		D(0, X, "Pause"), D(0, L, "Left difficulty A/B"), D(0, R, "Right difficulty A/B"),
		PAD(1), D(1, B, "Left button"), D(1, A, "Right button"), { 0, 0, 0, 0, NULL },
	};
	static const struct retro_input_descriptor lynx[] = {
		PAD(0), D(0, A, "A"), D(0, B, "B"), D(0, L, "Option 1"), D(0, R, "Option 2"), D(0, START, "Pause"),
		{ 0, 0, 0, 0, NULL },
	};
	const struct retro_input_descriptor* list[] = { a26, a52, a78, lynx };
	environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void*) list[core->system]);
#undef D
#undef PAD
#undef A52
}

bool retro_load_game(const struct retro_game_info* game) {
	if (!game || !game->data || !game->size) {
		return false;
	}
	enum retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
	if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format)) {
		return false;
	}
	const char* path = game->path ? game->path : "";
	baseName(path, gameName, sizeof(gameName));
	gameSize = game->size;
	gameData = malloc(gameSize);
	memcpy(gameData, game->data, gameSize);
	core = coreFor(path, gameData, gameSize, gameName);
	if (!core) {
		message("armATR: this file isn't a game for any console it runs");
		return false;
	}
	const char* r = optionValue(environ_cb, "armatr_region");
	enum AtrRegion region = !r || !strcmp(r, "auto") ? ATR_REGION_AUTO : !strcmp(r, "pal") ? ATR_REGION_PAL
		: !strcmp(r, "secam") ? ATR_REGION_SECAM : ATR_REGION_NTSC;
	loadBios(region);
	struct AtrGame g = { .data = gameData, .size = gameSize, .name = gameName, .bios = bios, .biosSize = biosSize,
		.region = region, .option = coreOption };
	char error[256] = "";
	console = core->create(&g, error, sizeof(error));
	if (!console) {
		char text[320];
		snprintf(text, sizeof(text), "armATR: %s", error[0] ? error : "the game didn't load");
		message(text);
		if (log_cb) {
			log_cb(RETRO_LOG_ERROR, "%s\n", text);
		}
		free(gameData);
		gameData = NULL;
		return false;
	}
	if (log_cb) {
		log_cb(RETRO_LOG_INFO, "armATR: %s, %s%s\n", core->name, gameName, bios ? " with its BIOS" : "");
	}
	switches = 0;
	memset(held, 0, sizeof(held));
	memset(paddle, 0, sizeof(paddle));
	describeInput();
	return true;
}

bool retro_load_game_special(unsigned type, const struct retro_game_info* info, size_t num) {
	return false;
}

void retro_unload_game(void) {
	if (console) {
		core->destroy(console);
	}
	console = NULL;
	free(gameData);
	gameData = NULL;
	free(bios);
	bios = NULL;
}

unsigned retro_get_region(void) {
	return console && core->fps(console) < 55 ? RETRO_REGION_PAL : RETRO_REGION_NTSC;
}

static bool button(unsigned port, unsigned id) {
	return input_state_cb(port, RETRO_DEVICE_JOYPAD, 0, id) != 0;
}

// True once when the button goes down
static bool pressed(unsigned port, unsigned id) {
	bool now = button(port, id);
	bool was = held[port][id];
	held[port][id] = now;
	return now && !was;
}

static int16_t axis(unsigned port, unsigned index, unsigned id) {
	return input_state_cb(port, RETRO_DEVICE_ANALOG, index, id);
}

static bool key(unsigned k) {
	return input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, k) != 0;
}

static uint32_t stick(unsigned port, uint32_t up, uint32_t down, uint32_t left, uint32_t right) {
	return (button(port, RETRO_DEVICE_ID_JOYPAD_UP) ? up : 0) | (button(port, RETRO_DEVICE_ID_JOYPAD_DOWN) ? down : 0)
		| (button(port, RETRO_DEVICE_ID_JOYPAD_LEFT) ? left : 0) | (button(port, RETRO_DEVICE_ID_JOYPAD_RIGHT) ? right : 0);
}

// A keypad's twelve keys from the keyboard (1 2 3, 4 5 6, 7 8 9, * 0 #), as bits from the first
static uint32_t keypad(const unsigned keys[12]) {
	uint32_t bits = 0;
	for (int i = 0; i < 12; i++) {
		bits |= key(keys[i]) ? 1u << i : 0;
	}
	return bits;
}

// The 2600's switches: buttons that flip them, as a console's switches stay where they're put
static void flip(unsigned id, uint32_t bit, const char* name) {
	if (pressed(0, id)) {
		switches ^= bit;
		char text[64];
		snprintf(text, sizeof(text), "%s: %s", name, bit == 4 ? (switches & bit ? "B&W" : "colour") : switches & bit ? "A" : "B");
		message(text);
	}
}

// Bit numbers for the 2600 and 5200 consoles' own constants, kept here so this file needs only atr.h
enum {
	UP = 1, DOWN = 2, LEFT = 4, RIGHT = 8, FIRE = 16, FIRE_B = 32,
	A26_KEY = 1 << 8, A26_RESET = 1, A26_SELECT = 2, A26_BW = 4, A26_LEFT_PRO = 8, A26_RIGHT_PRO = 16,
	A52_KEY = 1 << 8, A52_START = 1 << 20, A52_PAUSE = 1 << 21, A52_RESET = 1 << 22,
	A78_RESET = 1, A78_SELECT = 2, A78_PAUSE = 4, A78_LEFT_A = 8, A78_RIGHT_A = 16,
	LYNX_OPTION_1 = 64, LYNX_OPTION_2 = 128, LYNX_PAUSE = 256,
};

static void read2600(struct AtrInput* in) {
	static const unsigned keys[2][12] = {
		{ RETROK_1, RETROK_2, RETROK_3, RETROK_q, RETROK_w, RETROK_e, RETROK_a, RETROK_s, RETROK_d, RETROK_z, RETROK_x, RETROK_c },
		{ RETROK_8, RETROK_9, RETROK_0, RETROK_i, RETROK_o, RETROK_p, RETROK_k, RETROK_l, RETROK_SEMICOLON, RETROK_COMMA, RETROK_PERIOD, RETROK_SLASH },
	};
	// Players go to the ports in order; a paddle pair takes two of them
	unsigned player = 0;
	for (int port = 0; port < 2; port++) {
		enum AtrDevice d = core->device ? core->device(console, port) : ATR_JOYSTICK;
		struct AtrPort* p = &in->port[port];
		if (d == ATR_PADDLES) {
			for (int i = 0; i < 2 && player < 4; i++, player++) {
				// Right turns the paddle clockwise. The stick and D-pad turn it while held (a game uses
				// only part of the knob's turn, so a stick standing for the whole turn would leave
				// most of its throw doing nothing), and the mouse turns it as far as it moves.
				int stickX = axis(player, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
				int x;
				if (optionIs(environ_cb, "armatr_paddle", "absolute")) {
					x = stickX;
				} else {
					int turn = stickX > -4096 && stickX < 4096 ? 0 : stickX / 48;
					turn += button(player, RETRO_DEVICE_ID_JOYPAD_RIGHT) ? 512 : 0;
					turn -= button(player, RETRO_DEVICE_ID_JOYPAD_LEFT) ? 512 : 0;
					turn += input_state_cb(player, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_X) * 128;
					x = paddle[player] + turn;
					x = x < -32768 ? -32768 : x > 32767 ? 32767 : x;
					paddle[player] = x;
				}
				p->buttons |= input_state_cb(player, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_LEFT) ? (i ? FIRE_B : FIRE) : 0;
				if (i) {
					p->y = x;
				} else {
					p->x = x;
				}
				p->buttons |= button(player, RETRO_DEVICE_ID_JOYPAD_B) || button(player, RETRO_DEVICE_ID_JOYPAD_A)
					? (i ? FIRE_B : FIRE) : 0;
			}
			continue;
		}
		if (player >= 4) {
			continue;
		}
		p->buttons = stick(player, UP, DOWN, LEFT, RIGHT) | (button(player, RETRO_DEVICE_ID_JOYPAD_B) ? FIRE : 0)
			| (button(player, RETRO_DEVICE_ID_JOYPAD_A) ? (d == ATR_GENESIS ? FIRE_B : FIRE) : 0);
		p->x = axis(player, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
		if (d == ATR_KEYPAD) {
			p->buttons |= keypad(keys[port]) * A26_KEY;
		}
		player++;
	}
	flip(RETRO_DEVICE_ID_JOYPAD_L, A26_LEFT_PRO, "Left difficulty");
	flip(RETRO_DEVICE_ID_JOYPAD_R, A26_RIGHT_PRO, "Right difficulty");
	flip(RETRO_DEVICE_ID_JOYPAD_L2, A26_BW, "TV type");
	in->console = switches | (button(0, RETRO_DEVICE_ID_JOYPAD_START) || key(RETROK_F2) ? A26_RESET : 0)
		| (button(0, RETRO_DEVICE_ID_JOYPAD_SELECT) || key(RETROK_F1) ? A26_SELECT : 0);
}

static void read5200(struct AtrInput* in) {
	static const unsigned keys[12] = { RETROK_1, RETROK_2, RETROK_3, RETROK_4, RETROK_5, RETROK_6, RETROK_7, RETROK_8,
		RETROK_9, RETROK_MINUS, RETROK_0, RETROK_EQUALS };
	for (unsigned port = 0; port < 4; port++) {
		struct AtrPort* p = &in->port[port];
		p->buttons = stick(port, UP, DOWN, LEFT, RIGHT) | (button(port, RETRO_DEVICE_ID_JOYPAD_B) ? FIRE : 0)
			| (button(port, RETRO_DEVICE_ID_JOYPAD_A) ? FIRE_B : 0)
			| (button(port, RETRO_DEVICE_ID_JOYPAD_START) ? A52_START : 0)
			| (button(port, RETRO_DEVICE_ID_JOYPAD_SELECT) ? A52_PAUSE : 0)
			| (button(port, RETRO_DEVICE_ID_JOYPAD_R3) ? A52_RESET : 0);
		// The keypad's keys in their order: 1 2 3 4 5 6 7 8 9 * 0 #
		uint32_t k = (button(port, RETRO_DEVICE_ID_JOYPAD_L) ? 1 << 0 : 0) | (button(port, RETRO_DEVICE_ID_JOYPAD_R) ? 1 << 1 : 0)
			| (button(port, RETRO_DEVICE_ID_JOYPAD_L2) ? 1 << 2 : 0) | (button(port, RETRO_DEVICE_ID_JOYPAD_X) ? 1 << 9 : 0)
			| (button(port, RETRO_DEVICE_ID_JOYPAD_R2) ? 1 << 10 : 0) | (button(port, RETRO_DEVICE_ID_JOYPAD_Y) ? 1 << 11 : 0);
		if (port == 0) {
			k |= keypad(keys);
			p->buttons |= key(RETROK_F4) ? A52_START : 0;
			p->buttons |= key(RETROK_F3) ? A52_PAUSE : 0;
		}
		p->buttons |= k * A52_KEY;
		p->x = axis(port, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
		p->y = axis(port, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y);
	}
}

static void read7800(struct AtrInput* in) {
	for (unsigned port = 0; port < 2; port++) {
		in->port[port].buttons = stick(port, UP, DOWN, LEFT, RIGHT) | (button(port, RETRO_DEVICE_ID_JOYPAD_B) ? FIRE : 0)
			| (button(port, RETRO_DEVICE_ID_JOYPAD_A) ? FIRE_B : 0);
	}
	flip(RETRO_DEVICE_ID_JOYPAD_L, A78_LEFT_A, "Left difficulty");
	flip(RETRO_DEVICE_ID_JOYPAD_R, A78_RIGHT_A, "Right difficulty");
	in->console = switches | (button(0, RETRO_DEVICE_ID_JOYPAD_START) ? A78_RESET : 0)
		| (button(0, RETRO_DEVICE_ID_JOYPAD_SELECT) ? A78_SELECT : 0) | (button(0, RETRO_DEVICE_ID_JOYPAD_X) ? A78_PAUSE : 0);
}

static void readLynx(struct AtrInput* in) {
	in->port[0].buttons = stick(0, UP, DOWN, LEFT, RIGHT) | (button(0, RETRO_DEVICE_ID_JOYPAD_A) ? FIRE : 0)
		| (button(0, RETRO_DEVICE_ID_JOYPAD_B) ? FIRE_B : 0) | (button(0, RETRO_DEVICE_ID_JOYPAD_L) ? LYNX_OPTION_1 : 0)
		| (button(0, RETRO_DEVICE_ID_JOYPAD_R) ? LYNX_OPTION_2 : 0) | (button(0, RETRO_DEVICE_ID_JOYPAD_START) ? LYNX_PAUSE : 0);
}

void retro_run(void) {
	bool updated = false;
	if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
		optionsForget();
	}
	input_poll_cb();
	struct AtrInput in;
	memset(&in, 0, sizeof(in));
	for (int p = 0; p < 4; p++) {
		in.port[p].gunX = in.port[p].gunY = -1;
	}
	switch (core->system) {
	case ATR_2600: read2600(&in); break;
	case ATR_5200: read5200(&in); break;
	case ATR_7800: read7800(&in); break;
	default: readLynx(&in); break;
	}
	core->run(console, &in);

	// A 2600 game settles its frame rate and height after a few frames, and a Lynx game sets its own
	struct AtrVideo v;
	currentVideo(&v);
	double fps = core->fps(console);
	if (fps != lastFps) {
		struct retro_system_av_info av;
		retro_get_system_av_info(&av);
		environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &av);
	} else if (v.width != lastWidth || v.height != lastHeight || v.aspect != lastAspect) {
		struct retro_game_geometry g;
		geometry(&g, &v);
		environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &g);
		lastWidth = v.width;
		lastHeight = v.height;
		lastAspect = v.aspect;
	}
	video_cb(v.pixels, v.width, v.height, (size_t) v.pitch * sizeof(uint32_t));

	int16_t samples[2048 * 2];
	int count;
	while ((count = core->audio(console, samples, 2048)) > 0) {
		audio_batch_cb(samples, count);
	}
}

size_t retro_serialize_size(void) {
	return console && core->stateSize ? core->stateSize(console) : 0;
}

bool retro_serialize(void* data, size_t size) {
	return console && core->stateSave && size >= core->stateSize(console) && core->stateSave(console, data);
}

bool retro_unserialize(const void* data, size_t size) {
	return console && core->stateLoad && core->stateLoad(console, data, size);
}

void retro_cheat_reset(void) {
}

void retro_cheat_set(unsigned index, bool enabled, const char* code) {
}

static uint8_t* memoryFor(unsigned id, size_t* size) {
	*size = 0;
	if (!console || !core->memory) {
		return NULL;
	}
	if (id == RETRO_MEMORY_SAVE_RAM) {
		return core->memory(console, ATR_MEMORY_SAVE, size);
	}
	if (id == RETRO_MEMORY_SYSTEM_RAM) {
		return core->memory(console, ATR_MEMORY_RAM, size);
	}
	return NULL;
}

void* retro_get_memory_data(unsigned id) {
	size_t size;
	return memoryFor(id, &size);
}

size_t retro_get_memory_size(unsigned id) {
	size_t size;
	memoryFor(id, &size);
	return size;
}
