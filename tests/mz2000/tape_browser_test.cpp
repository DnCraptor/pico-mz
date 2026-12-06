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
using mz2000::DeleteMedia;
using mz2000::MediaIdentity;
struct DeleteProbe {
    MediaIdentity identity{};
    DeleteMedia inspection=DeleteMedia::Ok, removal=DeleteMedia::Ok;
    unsigned inspected=0, removed=0;
    std::string path;
    DeleteMedia inspect(const char* p, MediaIdentity& out) {
        ++inspected; path=p; out=identity; return inspection;
    }
    DeleteMedia remove(const char* p) {
        check(path==p); ++removed; return removal;
    }
};
static void testDelete() {
    TapeBrowser b;
    char path[TapeBrowser::PathCapacity];
    check(!b.selectedFilePath(path));
    b.beginScan(); check(b.offer("Folder.d88",true));
    check(b.offer("DISK MONITOR.D88",false)); check(b.offer("boot.MZT",false));
    check(b.offer("basic.dat",false)); b.endScan();
    check(!b.selectedFilePath(path));
    b.selected=1;
    check(b.selectedFilePath(path) && std::string(path)=="0:/mz/DISK MONITOR.D88");
    int vol=0, other=0;
    MediaIdentity mounted[]={{&vol,100},{&vol,101},{&vol,102},{&vol,103},{&vol,104}};
    DeleteProbe f;
    for (const auto& id:mounted) {
        f.identity=id;
        check(mz2000::removeMedia(f,path,mounted,5)==DeleteMedia::Mounted);
        // Alias spelling of the same file must not bypass the guard.
        check(mz2000::removeMedia(f,"0:/mz/DISKMO~1.D88",mounted,5)==DeleteMedia::Mounted);
    }
    check(f.inspected==10 && f.removed==0);
    for (auto error:{DeleteMedia::Missing,DeleteMedia::Protected,DeleteMedia::IoError}) {
        f.inspection=error;
        check(mz2000::removeMedia(f,path,mounted,5)==error && f.removed==0);
    }
    f.inspection=DeleteMedia::Ok; f.identity={&other,100};
    check(mz2000::removeMedia(f,path,mounted,5)==DeleteMedia::Ok && f.removed==1);
    f.identity={&vol,200}; f.removal=DeleteMedia::IoError;
    check(mz2000::removeMedia(f,path,mounted,5)==DeleteMedia::IoError && f.removed==2);
    // Ejected / empty invalid images can be cleaned up.
    mounted[0]={}; f.identity={&vol,100}; f.removal=DeleteMedia::Ok;
    check(mz2000::removeMedia(f,path,mounted,5)==DeleteMedia::Ok && f.removed==3);
    f.identity={&vol,0};
    check(mz2000::removeMedia(f,path,mounted,5)==DeleteMedia::Ok && f.removed==4);
    b.selected=2; check(b.selectedFilePath(path) && std::string(path)=="0:/mz/boot.MZT");
    b.selected=3; check(b.selectedFilePath(path) && std::string(path)=="0:/mz/basic.dat");
    b.selected=4; check(!b.selectedFilePath(path));
    check(b.enter(std::string(255,'a').c_str()));
    b.beginScan(); check(b.offer((std::string(251,'b')+".d88").c_str(),false)); b.endScan();
    check(!b.selectedFilePath(path)); // combined path exceeds capacity
}
int main() {
    testDelete();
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
    check(b.count == 15 && b.more && b.entries[0].directory);
    check(std::string(b.entries[14].name) == "tape 13.MZF");
    check(b.nextPage()); scan(b, 99);
    check(b.first == 15 && b.count == 15 && b.more && b.selected == 0);
    check(std::string(b.entries[0].name) == "tape 14.mzt");
    while (b.nextPage()) scan(b, 99);
    check(b.first == 90 && b.count == 10 && !b.more);
    check(std::string(b.entries[9].name) == "tape 98.mzt");
    check(b.prevPage()); scan(b, 99);
    check(b.first == 75 && b.count == 15);
    b.selected = 14; scan(b, 86); check(b.count == 12 && b.selected == 11);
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
    scan(b, 14); check(b.count == 15 && !b.more);
    // No fixed total-file limit: reach entries far past a conventional list cap.
    scan(b, 3000);
    for (unsigned i = 0; i < 150; ++i) { check(b.nextPage()); scan(b, 3000); }
    check(b.first == 2250 && std::string(b.entries[0].name) == "tape 2249.MZF");
    std::puts("tape browser: PASS");
}
