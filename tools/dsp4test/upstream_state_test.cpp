// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) StackBlender LLC
// Saving and loading the chip's state mid-command changes nothing; and some commands' known
// answers.
#include "dsp4/Dsp4.h"

#include <cstdio>
#include <initializer_list>
#include <vector>

static int failures = 0;
static void expect(bool ok, const char* what) {
	if(!ok) std::printf("FAIL %s\n", what), failures++;
}

static void put(dsp4::Dsp4& chip, uint16_t w) { chip.writeData(uint8_t(w)); chip.writeData(uint8_t(w >> 8)); }
static uint16_t get(dsp4::Dsp4& chip) { uint16_t lo = chip.readData(); return uint16_t(lo | chip.readData() << 8); }

int main() {
	using dsp4::Dsp4;
	{
		Dsp4 chip;
		put(chip, 0x00); put(chip, 3); put(chip, 0xfffb);
		expect(get(chip) == 0xfff1 && get(chip) == 0xffff, "00: 3 x -5");
		put(chip, 0x11); put(chip, 0xff00); put(chip, 0x0064); put(chip, 0xffce); put(chip, 0x003c);
		expect(get(chip) == 0xa2e1, "11: four values / 48, a nibble each");
		put(chip, 0x0a); put(chip, 0x4000); put(chip, 0x0000); put(chip, 0x1000);
		expect(get(chip) == 24 && get(chip) == 0 && get(chip) == 0 && get(chip) == 0, "0A: halfway to 48");
		put(chip, 0x03); put(chip, 5); put(chip, 0x0b); put(chip, 0x40); put(chip, 0x20); put(chip, 0x1000);
		expect(get(chip) == 1 && get(chip) == 0x2040 && get(chip) == 0x1000, "03: the first sprite");
		put(chip, 0x0b);
		put(chip, 0x1c8); put(chip, 0x30); put(chip, 0x1200);
		expect(get(chip) == 1 && get(chip) == 0x30c8 && get(chip) == 0x1200, "0B: a sprite");
		put(chip, 0x06);
		std::vector<uint16_t> table;
		for(int i = 0; i < 16; i++) table.push_back(get(chip));
		expect(table[0] == 0x0004, "06: the high table (the second sprite's x is over 255)");
		expect(chip.readStatus() == 0x80, "status");
	}
	{
		// A road (01) and sprites (09), with a save and load after every transfer: the same answers.
		std::vector<std::pair<bool, uint16_t>> stream;  // write?, word
		auto w = [&](std::vector<uint16_t> v) { for(auto x : v) stream.push_back({true, x}); };
		auto r = [&](int n) { for(int i = 0; i < n; i++) stream.push_back({false, 0}); };
		w({0x01, 0, 0x30, 0x30, 0xff00, 0x100, 0x110, 0, 0x40, 0x100, 0x500, 0x80, 0, 0, 0, 0, 0x6000,
		   0, 0, 0, 0, 0, 0});
		r(5 + 12 * 3);
		w({0x3000, 0, 0, 0}); r(5 + 18 * 3);
		w({0x8000});
		w({0x03, 5, 0x0b, 0x40, 0x20, 0x1000}); r(3);
		w({0x09, 0x0080, 0x00a0, 0, 0, 0x0100, 0x0004, 0x00c0, 0x0020, 0x9000, 0x0100, 0x0030, 0x0030, 0, 0,
		   0x6000, 0});
		r(1);
		w({0x0000, 0x1e00, 0x2000, 0xfff0, 0xffe0}); r(4);
		w({0x0000, 0x0010, 0x3000, 0x0018, 0x0010, 0x0100, 0x0000, 0x1800, 0x2010, 0xffe8, 0xfffb}); r(4);
		w({0x0000, 0x0000, 0x8000, 0x06}); r(16);
		Dsp4 straight, saved;
		std::vector<uint16_t> a, b;
		for(auto [write, word] : stream) {
			if(write) put(straight, word), put(saved, word);
			else a.push_back(get(straight)), b.push_back(get(saved));
			auto state = saved.saveState();
			Dsp4 fresh;
			expect(fresh.loadState(state.data(), state.size()), "load a saved state");
			saved = fresh;
		}
		expect(a == b, "saving and loading each transfer changes nothing");
		expect(a[0] == 0x40 && a[3] == 0x24 && a[4] == 12 && a[5] == 0x0500 && a[6] == 0xfff0 && a[7] == 0x0140, "01: the first segment");
		Dsp4 chip;
		uint8_t junk[3] = {1, 2, 3};
		expect(!chip.loadState(junk, 3), "a blob that isn't a state is refused");
	}
	{
		// A farther vehicle must be occluded by an earlier, higher road
		// segment, not revealed when the track descends beyond the crest.
		// All words below are synthetic; no cart data is used.
		auto vehicle = [](int firstRow, int dy) {
			Dsp4 chip;
			auto words = [&](std::initializer_list<uint16_t> v) {
				for(auto word : v) put(chip, word);
			};
			words({0x03, 5, 11, 0, 0, 0});
			for(int i = 0; i < 3; ++i) get(chip);
			words({0x09, 128, 128, 0, 0, 256, 4, 192});
			put(chip, uint16_t(firstRow));
			words({0, 48, 0x9000, 0, 0, 64, 0, 0, 0x4000, 0});
			expect(get(chip) == 0, "09: vehicle projection reply");
			words({0, 0x1000, 0x2000});
			put(chip, uint16_t(dy)); put(chip, 0);
			std::vector<uint16_t> out;
			for(int i = 0; i < 2; ++i) {
				uint16_t flag = get(chip);
				if(flag == 0) break;
				expect(flag == 1, "09: valid sprite packet");
				out.push_back(get(chip)); out.push_back(get(chip));
			}
			if(out.size() == 4) expect(get(chip) == 0, "09: mask and sprite terminator");
			words({0, 0x8000, 0x06});
			uint16_t high = get(chip);
			for(int i = 1; i < 16; ++i) get(chip);
			expect(high == (out.empty() ? 0 : out.size() == 2 ? 8 : 40),
			       "06: only emitted sprites occupy high-table entries");
#if defined(SNDBG_LOG) && SNDBG_LOG
            const auto debug = chip.takeDebugCounters();
            expect(debug.vehicleClipRaised == unsigned(firstRow < 48), "09: raised clip diagnostic");
            expect(debug.vehicleExtraHidden == unsigned(firstRow == 16 && dy == 0), "09: extra hidden diagnostic");
            expect(debug.vehicleExtraMask == unsigned(firstRow == 16 && dy == -24), "09: extra mask diagnostic");
#endif
			return out;
		};
		expect(vehicle(48, 0) == std::vector<uint16_t>{0xa080, 0x3000},
		       "09: flat road vehicle retained");
		expect(vehicle(16, 0).empty(), "09: distant vehicle behind hill hidden");
		expect(vehicle(16, -24) == std::vector<uint16_t>{0x9080, 0x00ee, 0x8880, 0x3000},
		       "09: vehicle crossing crest clipped by mask");
	}
	{
		// A view reply is followed by signed vertical lift and an attribute,
		// not a tile. Test both collision displacement and a jump, including
		// save/restore at each of the new input labels.
		Dsp4 chip;
		auto words = [&](std::initializer_list<uint16_t> v) {
			for(auto w : v) put(chip, w);
		};
		auto restore = [&]() {
			auto state = chip.saveState();
			Dsp4 fresh;
			expect(fresh.loadState(state.data(),state.size()), "09: lift state resumes");
			chip = fresh;
		};
		words({0x03,5,11,0,0,0});
		for(int i=0;i<3;++i) get(chip);
		// p2=0x8000, impact Y=16, car Y=48; projected Y=16.
		words({0x09,128,128,0,0,256,4,192,64,
		       0x9000,0x8000,16,48,0,0,0x4000,0});
		expect(get(chip)==0, "09: projected x");
		restore();
		put(chip,0xfff8); // lift car by 8 pixels
		restore();
		words({0x1000,0x2000,0,0});
		expect(get(chip)==1 && get(chip)==0x8880 && get(chip)==0x3000 && get(chip)==0,
		       "09: displaced and lifted car stays aligned");
		words({0,0x8000,0x06});
		expect(get(chip)==8, "09: one car in OAM high table");
		for(int i=1;i<16;++i) get(chip);
		expect(chip.readStatus()==0x80, "09: lift does not consume next command");
	}
	{
		// Seven 16px clipped sprites use 28 slots on their overlapping
		// rows. Two 8px clipped sprites bring that to 32. A third 8px
		// pair cannot be admitted: each alone fits (33), together 34.
		Dsp4 chip;
		auto words = [&](std::initializer_list<uint16_t> v) {
			for(auto w : v) put(chip, w);
		};
		auto masked = [&]() {
			expect(get(chip) == 1, "09: mask present");
			get(chip); expect(get(chip) == 0x00ee, "09: mask tile");
			expect(get(chip) == 1, "09: sprite present");
			get(chip); get(chip); expect(get(chip) == 0, "09: packet end");
		};
		words({0x03, 5, 11, 0, 0, 0});
		for(int i=0;i<3;++i) get(chip);
		words({0x09,128,128,0,0,256,4,192,48,0x9000,0,0,64,0,0,0x4000,0});
		expect(get(chip) == 0, "09: budget fixture view");
		words({0,0x1000});
		for(int i=0;i<7;++i) { words({0x2000,8,0}); masked(); }
		words({0,0x2000,12,0}); masked();
		words({0x2000,12,0}); masked();
		words({0x2000,12,0});
		expect(get(chip) == 0, "09: overlapping mask+sprite must fit together");
		words({0,0x8000,0x06});
		uint16_t table[16];
		for(auto &w : table) w = get(chip);
		expect(table[0] == 0xaaa8 && table[1] == 0x2aaa && table[2] == 0,
		       "06: rejected pair must not consume high-table entries");
	}
	{
		// Completely offscreen sprites must not occupy an OAM slot.
		// A partially visible 16px sprite at the edge must still be emitted.
		Dsp4 chip;
		auto words = [&](std::initializer_list<uint16_t> v) {
			for(auto w : v) put(chip, w);
		};
		words({0x03, 5, 11, 0, 0, 0});
		for(int i=0;i<3;++i) get(chip);
		words({0x09,128,128,0,0,256,4,220,48,
		       0x9000,0,0,0,0,0,0x4000,0});
		expect(get(chip) == 0, "09: viewport fixture view");
		words({0,0x1000,0x2000,0,128});
		expect(get(chip) == 0, "09: fully offscreen right edge rejected");
		words({0x2000,0, uint16_t(-144)});
		expect(get(chip) == 0, "09: fully offscreen left edge rejected");
		words({0x2000,uint16_t(-150),0});
		expect(get(chip) == 0, "09: fully offscreen top rejected");
		words({0x2000,0,127});
		expect(get(chip) == 1 && get(chip) == 0x80ff &&
		       get(chip) == 0x3000 && get(chip) == 0, "09: partial right edge stays visible");
		words({0,0x8000,0x06});
		expect(get(chip) == 8, "06: only visible sprite uses OAM slot");
		for(int i=1;i<16;++i) get(chip);
	}
    {
        // At the right edge, a 16px sprite contributes only one fetched
        // tile, but still consumes one of the PPU's 32 object slots.
        Dsp4 chip;
        auto words = [&](std::initializer_list<uint16_t> v) {
            for(auto w:v) put(chip,w);
        };
        words({0x03,5,11,0,0,0});
        for(int i=0;i<3;++i) get(chip);
        words({0x09,128,128,0,0,256,4,192,64,
               0x9000,0,0,0,0,0,0x4000,0});
        expect(get(chip)==0,"09: edge budget view");
        words({0,0x1000});
        for(int i=0;i<32;++i) {
            words({0x2000,0,127});
            expect(get(chip)==1 && get(chip)==0x80ff &&
                   get(chip)==0x3000 && get(chip)==0,"09: visible edge tile admitted");
        }
        words({0x2000,0,127});
        expect(get(chip)==0,"09: 33rd object rejected despite tile space");
        words({0,0x8000});
    }
    {
        // OP08 carries independent projected X values for two polygons.
        // A divergent terrain/road guide must not move both windows alike.
        Dsp4 chip;
        uint16_t setup[45] = {};
        for(int q=0;q<4;++q) { setup[q]=255; setup[16+q]=128; }
        setup[20]=0x200; setup[22]=0x400;
        setup[24]=setup[26]=10;
        setup[37]=64; setup[39]=96;
        put(chip,8);
        for(auto w:setup) put(chip,w);
        expect(get(chip)==0x4040,"08: initial window");
        for(auto w:{0x4000,80,9,110,9,0,0,0,0}) put(chip,uint16_t(w));
        expect(get(chip)==1 && get(chip)==0x200 && get(chip)==0x3030,
               "08: distinct first polygon guide");
        auto state=chip.saveState();
        Dsp4 restored;
        expect(restored.loadState(state.data(),state.size()),"08: resume polygon");
        expect(get(restored)==1 && get(restored)==0x400 && get(restored)==0x1212,
               "08: independent second polygon guide");
        for(auto w:{0x4000,84,8,114,8,0,0,0,0}) put(restored,uint16_t(w));
        expect(get(restored)==1 && get(restored)==0x1fc && get(restored)==0x2c2c,
               "08: retained first guide");
        expect(get(restored)==1 && get(restored)==0x3fc && get(restored)==0x0e0e,
               "08: retained second guide");
        put(restored,0x8000); expect(get(restored)==0,"08: end");
    }
	std::printf("%s\n", failures ? "dsp4: FAILED" : "dsp4: ok");
	return failures ? 1 : 0;
}
