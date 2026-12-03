/* Copyright (c) 2026 Magnominus
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ARMATR_A8_H
#define ARMATR_A8_H

#include "atr.h"
#include "common/blip.h"
#include "common/pokey.h"
#include "cpu/m6502.h"

// Atari's 6502 machines with ANTIC, GTIA and POKEY: the 5200 and the 400/800/XL/XE computers. One
// machine with two cores: the 5200 has its keypad controllers, 2K BIOS and cartridge; the computers
// add the PIA (joysticks, memory banking, the serial bus's command line), the keyboard and console
// keys, the OS ROM and BASIC, and the serial bus's disk drives.

// AtrPort.buttons on the 5200: the stick as a D-pad (or x and y for the real thing), the two fire
// buttons, the keypad's twelve keys from A52_KEY (1 2 3 4 5 6 7 8 9 * 0 #), then Start, Pause and
// Reset. On the computers a port is a joystick: the directions and A52_FIRE.
enum {
	A52_UP = 1, A52_DOWN = 2, A52_LEFT = 4, A52_RIGHT = 8, A52_FIRE = 16, A52_FIRE_TOP = 32, A52_KEY = 1 << 8,
	A52_START = 1 << 20, A52_PAUSE = 1 << 21, A52_RESET = 1 << 22
};

// AtrInput.console on the computers: the console keys, Reset, Break and the Help key, and
// AtrInput.key the key that is down (A8_KEY_DOWN | POKEY's code, with its shift and control bits)
enum { A8_START = 1, A8_SELECT = 2, A8_OPTION = 4, A8_RESET = 8, A8_BREAK = 16 };
enum { A8_KEY_DOWN = 0x100, A8_KEY_SHIFT = 0x40, A8_KEY_CONTROL = 0x80 };

enum { A8_WIDTH = 384, A8_HEIGHT = 240, A8_FIRST_LINE = 8 };

struct Antic {
	uint8_t dmactl, chactl, chbase, pmbase, hscrol, vscrol, nmien, nmist;
	uint16_t dlist, scan;
	// The row being shown: its instruction, the scan line within it and its last, and its bytes
	uint8_t instruction, rowLine, rowLast;
	bool rowDli, vscrolling, waitVblank;
	uint8_t row[48];
	uint8_t rowBytes;
	int line;
};

struct Gtia {
	uint8_t hposp[4], hposm[4], sizep[4], sizem, grafp[4], grafm, color[9], prior, vdelay, gractl, consol;
	// Collisions: missiles and players against the playfields and against players
	uint8_t mpf[4], ppf[4], mpl[4], ppl[4];
};

// The computers' PIA: port A the joysticks' directions, port B the XL/XE's memory banks, and their
// control registers (PACTL's and PBCTL's CA2/CB2 lines are the cassette motor and the serial bus's
// command line)
struct Pia {
	uint8_t outA, ddrA, outB, ddrB, pactl, pbctl;
};

enum A8Cart { A8_CART_NONE, A8_CART_8K, A8_CART_16K, A8_CART_XEGS, A8_CART_XEGS_SWITCH };

// A disk drive on the serial bus with its image: sectors of 128 or 256 bytes, the first three
// always 128; an ATX image also has each track's sectors where they are on the disk
struct A8Sector {
	uint32_t offset;
	uint16_t angle;
	uint8_t status;
	// Where the sector's weak (randomly read) bytes start, 0xFFFF for none
	uint16_t weak;
};

struct A8Disk {
	uint8_t* image;
	uint32_t size, dataOffset;
	uint16_t sectorSize, sectors;
	bool atx;
	// ATX: for each of 40 tracks, its sectors' numbers and where to find them
	struct A8Track {
		uint8_t count;
		uint8_t number[64];
		struct A8Sector sector[64];
	} track[40];
};

// The serial bus: the command frame being received, the device's reply being sent and when its
// next byte arrives
struct A8Sio {
	uint8_t frame[5];
	uint8_t frameCount;
	bool command;
	// The reply: bytes queued and when the next is due (a8Now's cycles)
	uint8_t reply[260];
	uint16_t replyCount, replySent;
	uint64_t nextByte;
	// The operation's time, between the acknowledgment and the result
	uint32_t operation;
	// A write's data frame still to come: how many bytes, and the sector it goes to
	uint16_t expect, writeSector;
	uint8_t writeData[260];
	uint16_t writeCount;
	uint8_t drive;
	// The drive's head and the last status
	uint8_t headTrack, driveStatus, fdcStatus;
	uint32_t weakSeed;
};

struct A8 {
	struct M6502 cpu;
	struct Antic antic;
	struct Gtia gtia;
	struct Pokey pokey;
	struct Pia pia;
	// The computers: 64K, and the 130XE's four 16K banks after it. The 5200 uses the first 16K.
	uint8_t ram[0x20000];
	uint8_t bios[0x800];
	uint8_t os[0x4000], basic[0x2000];
	bool computer, xl, xe, pal, basicOn, haveBasic;
	// The Reset and Break keys last frame, to act on a press
	bool resetHeld, breakHeld;
	int lines;
	// The 5200: what shows at each 4K from $4000 to $BFFF, as an offset into the cartridge
	uint32_t map[8];
	// The computers' cartridge: its kind, the bank at $8000 and whether it is switched off
	enum A8Cart cartKind;
	uint8_t cartBank;
	bool cartOff;
	uint8_t bus;
	// The line: its cycle, and how many of the cycles left are ANTIC's
	int cycle, stolen;
	// Machine cycles from power on to the start of this frame (a8Now gives the cycle now)
	uint64_t frameStart;
	// The computers hold Option through start-up so the XL's BASIC stays off
	int holdOption;
	bool wsync, drawn, frameDone;
	// GTIA's speaker (CONSOL bit 3), heard through the sound
	bool speaker;
	struct AtrInput input;
	uint32_t colors[256];
	uint32_t pixels[A8_WIDTH * A8_HEIGHT];
	struct Blip blip;
	int soundLevel;
	struct A8Sio sio;
	// Not in a save state: the cartridge and disk images
	uint8_t* rom;
	uint32_t romSize;
	bool bountyBob;
	uint32_t bobBase;
	struct A8Disk disk[4];
};

static inline uint64_t a8Now(const struct A8* a) {
	return a->frameStart + (uint64_t) a->antic.line * 114 + (uint64_t) a->cycle;
}

// sio.c: disk images and the drives on the serial bus
bool a8DiskLoad(struct A8Disk* d, const uint8_t* data, size_t size, char* error, size_t errorSize);
void a8DiskFree(struct A8Disk* d);
// A DOS 2 directory on the disk: sector 360's VTOC and a used entry at sector 361
bool a8DiskHasDos(const struct A8Disk* d);
// A byte the computer sent (SEROUT), and the command line going low or high (PBCTL's CB2)
void a8SioSend(struct A8* a, uint8_t byte);
void a8SioCommandLine(struct A8* a, bool asserted);
// The drive's next byte arrives when a8Now reaches a->sio.nextByte
void a8SioTick(struct A8* a);

// cart.c: the computers' cartridges
enum A8Cart a8CartDetect(const uint8_t* rom, size_t size);
// A byte from the cartridge's area ($8000-$BFFF), false if the cartridge doesn't drive it
bool a8CartRead(struct A8* a, uint16_t address, uint8_t* value);
// An access to $D500-$D5FF
void a8CartControl(struct A8* a, uint16_t address, uint8_t value);

#endif
