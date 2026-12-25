include $(DEVKITARM)/3ds_rules
.DEFAULT_GOAL := all
ARCH := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
FLAGS := -O2 -Wall -mword-relocations -ffunction-sections $(ARCH) -D__3DS__ -I$(CTRULIB)/include -I$(PORTLIBS)/include
LINK := -L$(PORTLIBS)/lib -L$(CTRULIB)/lib -lcitro2d -lcitro3d -ljansson -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz -lctru -lm

all: eshop.3dsx eshop.cia

main.o: main.c
	$(CC) $(FLAGS) -c $< -o $@

eshop.elf: main.o
	$(CC) -specs=3dsx.specs $(ARCH) $^ $(LINK) -o $@

eshop.smdh: assets.py
	python3 assets.py
	smdhtool --create "HB eShop" "Search and download homebrew" "zandizoo" icon.png $@

eshop.3dsx: eshop.elf eshop.smdh
	3dsxtool $< $@ --smdh=eshop.smdh --romfs=romfs

banner.bnr:
	python3 assets.py
	bannertool makebanner -i banner.png -a silent.wav -o $@

eshop.cia: eshop.elf eshop.smdh banner.bnr app.rsf
	makerom -f cia -o $@ -target t -exefslogo -elf eshop.elf -rsf app.rsf -icon eshop.smdh -banner banner.bnr
