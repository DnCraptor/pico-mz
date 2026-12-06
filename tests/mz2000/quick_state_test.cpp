// SPDX-License-Identifier: GPL-3.0-or-later
#include "pico/MzQuickState.h"
#include "pico/MzTapeBrowser.h"
#include <cstdio>
#include <cstdlib>
#include <string>
using mz2000::QuickStateKeys;
using mz2000::QuickStatePaths;
using mz2000::TapeBrowser;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while(0)

int main() {
    QuickStatePaths paths;
    CHECK(!paths.select(0) && !paths.select(9));
    QuickStateKeys keys;
    for(unsigned i=1;i<=8;++i) {
        CHECK(paths.select(i));
        const auto prefix="0:/mz/state_"+std::to_string(i);
        CHECK(paths.current==prefix+".mzs");
        CHECK(paths.previous==prefix+".bak");
        CHECK(paths.temp==prefix+".tmp");
        const uint8_t bit=uint8_t(1u<<(i-1));
        auto e=keys.update(bit,true,false,false,false);
        CHECK(e.slot==i && !e.load && e.consume);
        e=keys.update(bit,true,false,false,false);
        CHECK(!e.slot && e.consume); // held, not a second save
        e=keys.update(bit,false,true,false,false);
        CHECK(!e.slot && e.consume); // modifier change alone is not a load
        keys.update(0,false,false,false,false);
        e=keys.update(bit,false,true,false,false);
        CHECK(e.slot==i && e.load && e.consume);
        keys.update(0,false,false,false,false);
    }
    CHECK(!keys.update(1,false,false,false,false).consume); // guest F1 / browser help
    CHECK(!keys.update(1,true,false,false,false).slot); // already held F1
    keys.update(0,false,false,false,false);
    CHECK(!keys.update(128,true,false,true,false).consume); // tape audio chord
    keys.update(0,false,false,false,false);
    CHECK(!keys.update(1,true,true,false,false).consume);
    keys.update(0,false,false,false,false);
    CHECK(!keys.update(1,true,false,false,true).consume);
    keys.update(0,false,false,false,false);
    CHECK(keys.update(2,true,false,false,false).slot==2);
    CHECK(keys.update(6,true,false,false,false).slot==3); // independent F-key edges
    CHECK(!keys.update(4,true,false,false,false).slot);
    CHECK(TapeBrowser::stateName("state.mzs"));
    CHECK(TapeBrowser::stateName("Named save.MzS"));
    CHECK(!TapeBrowser::stateName(".mzs"));
    CHECK(!TapeBrowser::stateName("../a.mzs"));
    CHECK(!TapeBrowser::stateName("a.mzs.zip"));
    CHECK(!TapeBrowser::stateName("state_1.bak"));
    CHECK(!TapeBrowser::stateName("state_1.tmp"));
    CHECK(!TapeBrowser::tapeName("a.mzs") && !TapeBrowser::diskName("a.mzs") && !TapeBrowser::datName("a.mzs"));
    TapeBrowser browser;
    CHECK(browser.enter("Snapshots"));
    browser.beginScan();
    CHECK(browser.offer("state_1.tmp",false));
    CHECK(browser.offer("state_1.bak",false));
    CHECK(browser.offer("Named save.MZS",false));
    CHECK(browser.offer("Folder.mzs",true));
    CHECK(browser.offer("boot.mzt",false));
    browser.endScan();
    CHECK(browser.count==3 && !browser.entries[0].directory);
    char path[TapeBrowser::PathCapacity];
    CHECK(browser.selectedFilePath(path) && std::string(path)=="0:/mz/Snapshots/Named save.MZS");
    browser.selected=1;
    CHECK(!browser.selectedFilePath(path));
    browser.selected=2;
    CHECK(browser.selectedFilePath(path) && std::string(path)=="0:/mz/Snapshots/boot.mzt");
    std::puts("Eight quick slots / key edges / named MZS browser: PASS");
}
