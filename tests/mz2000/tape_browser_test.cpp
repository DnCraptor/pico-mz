// SPDX-License-Identifier: GPL-3.0-or-later
#include "pico/MzTapeBrowser.h"
#include <cstdio>
#include <cstdlib>
#include <string>
using mz2000::TapeBrowser;

static void check(bool ok) { if (!ok) std::abort(); }
static void scan(TapeBrowser& b, unsigned files) {
    b.beginScan();
    check(b.offer(".", true));
    check(b.offer("..", true));
    check(b.offer("ipl.rom", false));
    check(b.offer("Games", true) || b.more);
    if (!b.more) for (unsigned i = 0; i < files; ++i) {
        const std::string name = "tape " + std::to_string(i) + (i & 1 ? ".MZF" : ".mzt");
        if (!b.offer(name.c_str(), false)) break;
        check(b.offer("junk.txt", false));
    }
    b.endScan();
}
int main() {
    check(TapeBrowser::tapeName("boot.MZT"));
    check(TapeBrowser::tapeName("some long name.MzF"));
    check(!TapeBrowser::tapeName(".mzt"));
    check(!TapeBrowser::tapeName("foo.mzt.zip"));
    check(!TapeBrowser::tapeName("../bad.mzt"));
    check(!TapeBrowser::tapeName("bad\\name.mzf"));
    check(!TapeBrowser::tapeName("0:bad.mzf"));
    check(!TapeBrowser::validName(""));
    check(!TapeBrowser::validName(".."));
    check(TapeBrowser::diskName("disk.D88"));
    check(TapeBrowser::diskName("disk.DsK"));
    check(TapeBrowser::dskName("disk.dsk"));
    check(!TapeBrowser::dskName(".dsk"));
    check(!TapeBrowser::dskName("../disk.dsk"));
    check(!TapeBrowser::diskName("disk.dsk.zip"));
    check(!TapeBrowser::tapeName("disk.dsk"));
    check(TapeBrowser::diskName("disk.2D"));
    check(TapeBrowser::rawDiskName("disk.2d"));
    check(!TapeBrowser::rawDiskName("disk.d88"));
    check(!TapeBrowser::rawDiskName(".2d"));
    check(!TapeBrowser::rawDiskName("../disk.2d"));
    check(TapeBrowser::diskName("long disk.d88"));
    check(!TapeBrowser::diskName(".d88"));
    check(!TapeBrowser::diskName("../bad.d88"));
    check(!TapeBrowser::diskName("disk.d88.zip"));
    check(!TapeBrowser::tapeName("disk.D88"));
    check(TapeBrowser::datName("MZ-1Z001.dat"));
    check(TapeBrowser::datName("MZ-1Z002.DaT"));
    check(!TapeBrowser::datName(".dat"));
    check(!TapeBrowser::datName("../bad.dat"));
    check(!TapeBrowser::datName("basic.dat.zip"));
    TapeBrowser b;
    b.beginScan(); check(b.offer("MZ-1Z001.dat", false)); b.endScan();
    check(b.count == 1 && std::string(b.entries[0].name) == "MZ-1Z001.dat");
    b.beginScan(); check(b.offer("disk.D88", false)); check(b.offer("disk.DsK", false)); b.endScan();
    check(b.count == 2 && std::string(b.entries[0].name) == "disk.D88" &&
          std::string(b.entries[1].name) == "disk.DsK");
    check(!b.parent());
    scan(b, 99);
    check(b.count == 14 && b.more && b.entries[0].directory);
    check(std::string(b.entries[13].name) == "tape 12.mzt");
    check(b.nextPage()); scan(b, 99);
    check(b.first == 14 && b.count == 14 && b.more && b.selected == 0);
    check(std::string(b.entries[0].name) == "tape 13.MZF");
    while (b.nextPage()) scan(b, 99);
    check(b.first == 98 && b.count == 2 && !b.more);
    check(std::string(b.entries[1].name) == "tape 98.mzt");
    check(b.prevPage()); scan(b, 99);
    check(b.first == 84 && b.count == 14);
    b.selected = 13; scan(b, 86); check(b.count == 3 && b.selected == 2);
    check(b.enter("Games"));
    check(std::string(b.path) == "0:/mz/Games" && b.first == 0 && b.selected == 0);
    char joined[TapeBrowser::PathCapacity];
    check(b.join(joined, "Long game.MZF"));
    check(std::string(joined) == "0:/mz/Games/Long game.MZF");
    check(!b.enter("..")); check(!b.enter("a/b"));
    check(b.parent() && !b.parent());
    std::string longName(255, 'a');
    check(b.enter(longName.c_str()));
    check(!b.enter(longName.c_str())); // path would exceed 511 bytes
    check(b.parent());
    check(!b.enter(std::string(256, 'x').c_str()));
    // A full final page must not imply another page.
    scan(b, 13); check(b.count == 14 && !b.more);
    // No fixed total-file limit: reach entries far past a conventional list cap.
    scan(b, 3000);
    for (unsigned i = 0; i < 150; ++i) { check(b.nextPage()); scan(b, 3000); }
    check(b.first == 2100 && std::string(b.entries[0].name) == "tape 2099.MZF");
    std::puts("tape browser: PASS");
}
