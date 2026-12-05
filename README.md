# Kindred Gold Wi-Fi setup

Two small homebrew apps, one for a modded DSi and one for a modded Old or New 3DS or 2DS. They copy the Wi-Fi firmware
of your own console into your Kindred Gold ROM. After that, Adventure Sync can use a WPA2 network or a phone hotspot when
the game runs in DSi mode from TWiLight Menu++.

This is only needed for Adventure Sync over WPA2. If you do not need it, you can skip it and play as usual.

## Tested consoles

- DSi XL: tested.
- New 2DS XL: tested.
- Old 3DS: not tested yet. Adventure Sync over WPA2 already works there, but the setup app itself has not been run on
  one so far. If you try it on an Old 3DS or Old 2DS, please tell us how it went.

## What it does

1. Reads the Wi-Fi firmware of your console:
   - DSi: the firmware file in the NAND, read only.
   - 3DS and 2DS: the NWM system module, read only, then takes the firmware out of it.
2. Keeps a copy on the SD card, in `_nds/kindredgold`, so the next run can use it.
3. Writes the firmware into a slot reserved for it inside your Kindred Gold ROM. The size of the ROM does not change.
4. Reads everything back to check it.

## What it does not do

- It never writes to the NAND of your console.
- On the SD card, it only writes the copy and the slot of the ROM you choose.
- On DSi, the NAND reader can only send read commands. `dsi/nand_ro_check.sh` checks this at every build and stops the
  build otherwise.

## No firmware here

This repository and the apps contain no firmware. Each player uses the firmware of their own console. Do not share a
Kindred Gold ROM that has the firmware in it.

## How to use

Follow the WPA2 guide on the Download page of the Kindred Gold website. In short:

1. Run the app of your console: `kg_wifi_setup.nds` from TWiLight Menu++ in DSi mode on a DSi, or
   `kg_wifi_setup.3dsx` from the Homebrew Launcher on a 3DS or 2DS.
2. Choose your Kindred Gold ROM and confirm.
3. Run the game in DSi mode. Run the app again after each update of the game.

## Building

- DSi: BlocksDS v1.25.0, then `make` in `dsi/`.
- 3DS: devkitARM and libctru (devkitPro), then `bash 3ds/build.sh kg_wifi_setup.3dsx`. The Docker command is at the top
  of `3ds/build.sh`.

## Credits

- BlocksDS and libnds by Antonio Niño Díaz and contributors. The NAND reader follows the SD/MMC code of libnds by
  profi200 and edo9300.
- GBATEK by Martin Korth.
- DSP1 by zoogie, for the way to read a system module on 3DS.
- 3dbrew.
- libctru and devkitPro.
- TWiLight Menu++ and nds-bootstrap by the DS-Homebrew team.

## License

MIT, see `LICENSE`. The ARM7 base of the DSi app comes from BlocksDS (Zlib) and the DSi Makefiles from BlocksDS (CC0).

Kindred Gold is a fan project. It is not affiliated with Nintendo, Game Freak or The Pokémon Company. Use at your own
risk.
