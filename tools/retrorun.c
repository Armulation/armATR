/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "../../magNES/shared/libretro/libretro.h"

#include <dlfcn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// retrorun <core.so> <game> <frames> [--ppm-every n prefix] [--ppm-range a b prefix]
//          [--input file] [--system dir]
//          [--option key=value]... [--cheat code]...
//          [--device port id]...
// Runs a game in any libretro core, headless, and writes its frames as pictures: the reference
// emulators' side of the comparisons. The input file's lines are "frame port bits" with bits a
// hex mask of libretro's joypad buttons (bit 0 B, 2 Select, 3 Start, 4 Up, 5 Down, 6 Left,
// 7 Right, 8 A ...), then optionally the left stick's x and y, each holding from that frame on.

static unsigned width, height, format = RETRO_PIXEL_FORMAT_0RGB1555;
static uint32_t* frame;
static uint32_t pads[4];
static const char* cheatCodes[16];
static int cheatCount;
static unsigned devices[4][2];
static int deviceCount;
// The left analog stick's x and y per port
static int16_t sticks[4][2];
static const char* systemDir = ".";
static const char* options[64][2];
static int optionCount;

static void logger(enum retro_log_level level, const char* fmt, ...) {
	(void) level;
	(void) fmt;
}

static bool environment(unsigned cmd, void* data) {
	switch (cmd) {
	case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
		format = *(const enum retro_pixel_format*) data;
		return true;
	case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
	case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
		*(const char**) data = systemDir;
		return true;
	case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
		((struct retro_log_callback*) data)->log = logger;
		return true;
	case RETRO_ENVIRONMENT_GET_VARIABLE: {
		struct retro_variable* v = data;
		v->value = NULL;
		for (int i = 0; i < optionCount; i++) {
			if (!strcmp(options[i][0], v->key)) {
				v->value = options[i][1];
			}
		}
		return v->value != NULL;
	}
	case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
		*(bool*) data = false;
		return true;
	case RETRO_ENVIRONMENT_GET_CAN_DUPE:
		*(bool*) data = true;
		return true;
	default:
		return false;
	}
}

static void video(const void* data, unsigned w, unsigned h, size_t pitch) {
	if (!data) {
		return;
	}
	if (w != width || h != height) {
		width = w;
		height = h;
		frame = realloc(frame, (size_t) w * h * 4);
	}
	for (unsigned y = 0; y < h; y++) {
		const uint8_t* row = (const uint8_t*) data + y * pitch;
		for (unsigned x = 0; x < w; x++) {
			uint32_t p;
			if (format == RETRO_PIXEL_FORMAT_XRGB8888) {
				p = ((const uint32_t*) row)[x] & 0xFFFFFF;
			} else if (format == RETRO_PIXEL_FORMAT_RGB565) {
				uint16_t v = ((const uint16_t*) row)[x];
				p = (uint32_t) (v >> 11 << 3) << 16 | (uint32_t) ((v >> 5 & 63) << 2) << 8 | (v & 31) << 3;
			} else {
				uint16_t v = ((const uint16_t*) row)[x];
				p = (uint32_t) ((v >> 10 & 31) << 3) << 16 | (uint32_t) ((v >> 5 & 31) << 3) << 8 | (v & 31) << 3;
			}
			frame[y * w + x] = p;
		}
	}
}

static void audioSample(int16_t l, int16_t r) {
}

static size_t audioBatch(const int16_t* data, size_t frames) {
	return frames;
}

static void inputPoll(void) {
}

static int16_t inputState(unsigned port, unsigned device, unsigned index, unsigned id) {
	if (port < 4 && device == RETRO_DEVICE_ANALOG && index == RETRO_DEVICE_INDEX_ANALOG_LEFT && id < 2) {
		return sticks[port][id];
	}
	if (port >= 4 || device != RETRO_DEVICE_JOYPAD) {
		return 0;
	}
	if (id == RETRO_DEVICE_ID_JOYPAD_MASK) {
		return (int16_t) pads[port];
	}
	return pads[port] >> id & 1;
}

#define SYMBOL(name) __typeof__(name)* p_##name = (__typeof__(name)*) dlsym(core, #name); if (!p_##name) { fprintf(stderr, "no " #name "\n"); return 2; }

int main(int argc, char** argv) {
	if (argc < 4) {
		fprintf(stderr, "usage: retrorun <core.so> <game> <frames> [--ppm-every n prefix] [--input file] [--system dir]\n");
		return 2;
	}
	long frames = atol(argv[3]), every = 0, from = 0, to = -1;
	const char* prefix = NULL;
	const char* inputPath = NULL;
	for (int i = 4; i < argc; i++) {
		if (!strcmp(argv[i], "--ppm-every") && i + 2 < argc) {
			every = atol(argv[++i]);
			prefix = argv[++i];
		} else if (!strcmp(argv[i], "--ppm-range") && i + 3 < argc) {
			from = atol(argv[++i]);
			to = atol(argv[++i]);
			prefix = argv[++i];
		} else if (!strcmp(argv[i], "--input") && i + 1 < argc) {
			inputPath = argv[++i];
		} else if (!strcmp(argv[i], "--system") && i + 1 < argc) {
			systemDir = argv[++i];
		} else if (!strcmp(argv[i], "--device") && i + 2 < argc && deviceCount < 4) {
			devices[deviceCount][0] = (unsigned) atoi(argv[++i]);
			devices[deviceCount++][1] = (unsigned) strtoul(argv[++i], NULL, 0);
		} else if (!strcmp(argv[i], "--cheat") && i + 1 < argc && cheatCount < 16) {
			cheatCodes[cheatCount++] = argv[++i];
		} else if (!strcmp(argv[i], "--option") && i + 1 < argc && optionCount < 64) {
			char* equals = strchr(argv[++i], '=');
			if (equals) {
				*equals = 0;
				options[optionCount][0] = argv[i];
				options[optionCount++][1] = equals + 1;
			}
		}
	}
	void* core = dlopen(argv[1], RTLD_NOW);
	if (!core) {
		fprintf(stderr, "%s\n", dlerror());
		return 2;
	}
	SYMBOL(retro_set_environment)
	SYMBOL(retro_set_video_refresh)
	SYMBOL(retro_set_audio_sample)
	SYMBOL(retro_set_audio_sample_batch)
	SYMBOL(retro_set_input_poll)
	SYMBOL(retro_set_input_state)
	SYMBOL(retro_init)
	SYMBOL(retro_load_game)
	SYMBOL(retro_run)
	SYMBOL(retro_get_system_info)
	p_retro_set_environment(environment);
	p_retro_set_video_refresh(video);
	p_retro_set_audio_sample(audioSample);
	p_retro_set_audio_sample_batch(audioBatch);
	p_retro_set_input_poll(inputPoll);
	p_retro_set_input_state(inputState);
	p_retro_init();
	struct retro_system_info system = { 0 };
	p_retro_get_system_info(&system);
	struct retro_game_info game = { .path = argv[2] };
	FILE* f = fopen(argv[2], "rb");
	if (!f) {
		fprintf(stderr, "%s: can't read\n", argv[2]);
		return 2;
	}
	fseek(f, 0, SEEK_END);
	game.size = ftell(f);
	fseek(f, 0, SEEK_SET);
	void* data = malloc(game.size);
	if (fread(data, 1, game.size, f) != game.size) {
		return 2;
	}
	fclose(f);
	if (!system.need_fullpath) {
		game.data = data;
	}
	if (!p_retro_load_game(&game)) {
		fprintf(stderr, "%s: the core didn't load it\n", argv[2]);
		return 1;
	}
	if (deviceCount) {
		SYMBOL(retro_set_controller_port_device)
		for (int i = 0; i < deviceCount; i++) {
			p_retro_set_controller_port_device(devices[i][0], devices[i][1]);
		}
	}
	if (cheatCount) {
		SYMBOL(retro_cheat_set)
		for (int i = 0; i < cheatCount; i++) {
			p_retro_cheat_set(i, true, cheatCodes[i]);
		}
	}
	struct {
		long frame;
		int port;
		unsigned bits;
		int x, y;
	} events[1024];
	int eventCount = 0;
	if (inputPath && (f = fopen(inputPath, "r"))) {
		char line[256];
		while (fgets(line, sizeof(line), f) && eventCount < 1024) {
			events[eventCount].x = events[eventCount].y = 0;
			if (sscanf(line, "%ld %d %x %d %d", &events[eventCount].frame, &events[eventCount].port,
					&events[eventCount].bits, &events[eventCount].x, &events[eventCount].y) >= 3) {
				eventCount++;
			}
		}
		fclose(f);
	}
	for (long n = 0; n < frames; n++) {
		for (int i = 0; i < eventCount; i++) {
			if (events[i].frame == n && events[i].port >= 0 && events[i].port < 4) {
				pads[events[i].port] = events[i].bits;
				sticks[events[i].port][0] = events[i].x;
				sticks[events[i].port][1] = events[i].y;
			}
		}
		p_retro_run();
		if (frame && ((every && (n + 1) % every == 0) || (n + 1 >= from && n + 1 <= to))) {
			char path[1024];
			snprintf(path, sizeof(path), "%s%05ld.ppm", prefix, n + 1);
			FILE* out = fopen(path, "wb");
			fprintf(out, "P6\n%u %u\n255\n", width, height);
			for (unsigned i = 0; i < width * height; i++) {
				uint8_t rgb[3] = { frame[i] >> 16, frame[i] >> 8, frame[i] };
				fwrite(rgb, 1, 3, out);
			}
			fclose(out);
		}
	}
	printf("%s %ux%u\n", system.library_name, width, height);
	fflush(stdout);
	// Cores' shutdowns are not this tool's business
	_exit(0);
}
