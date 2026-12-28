# BotW VR on PS5

**Play The Legend of Zelda: Breath of the Wild in VR on a PS5, with PS VR2 and the Sense controllers.**

This is [BetterVR](https://github.com/Crementif/BotW-BetterVR), the Breath of the Wild VR mod, running on
the console itself: no PC and no streaming. The game is playable and plays really well, at about 60 fps at
1x VR resolution (tested on firmware 13.60).

## What you get

- **Hyrule in full 3D**, with head tracking, in first person or third person.
- **Your hands are Link's hands:** swing swords, raise the shield, draw the bow, throw bombs and move
  metal with Magnesis.
- **You feel it:** vibration in the Sense controllers and the headset, and adaptive triggers that firm up
  as the bow is drawn.
- **Eye tracking, if you want it:** aim assist for throws and arrows, and Magnesis and Stasis that pick
  what you look at.
- **Comfort your way:** snap or smooth turning, adjustable height and menus, and a recenter by holding
  Options.
- **Community graphic packs**, chosen on the title screen and carried into VR.

## What you need

- A PS5 that runs homebrew (a HEN, elfldr and ShadowMount Plus). With etaHEN, add the app's title ID
  `PPSA98720` to the HEN's app jailbreak list. Setups with kstuff and no app jailbreak list also work
  on firmware 13.60; see [docs/HEN-SETUP.md](docs/HEN-SETUP.md).
- A PS VR2 headset set up in the PS5's settings, and both Sense controllers.
- Your own copy of **The Legend of Zelda: Breath of the Wild, Wii U version**, with update v208,
  dumped from your own disc or console.

No game files, keys, firmware or Sony SDK material are provided here, and none will be.

## Install

1. Get the latest release from ProsperoStore, or download the zip from the
   [releases](https://github.com/Papyszoo/botw-bettervr-ps5/releases).
2. Follow [docs/bettervr-ps5/INSTALL.md](docs/bettervr-ps5/INSTALL.md): the game's formats, where the
   files go, the HEN list entry and the VR settings. Updating keeps settings and saves.

The `testing` pre-release has the newest changes before they are tried on a console. To build it yourself,
see [docs/BUILDING.md](docs/BUILDING.md).

## Good to know

- **Firmware:** 13.60 is the tested one, and a player reports VR running on 12.40
  ([#2](https://github.com/Papyszoo/botw-bettervr-ps5/issues/2)). VR should also start on 5.50, 6.02, 6.50,
  7.20 to 13.42 and 14.00 to 14.42, but nobody has confirmed those yet. If yours doesn't match, the app says so
  and you can still play on the TV. A launch crash in VR is reported on 13.20
  ([#3](https://github.com/Papyszoo/botw-bettervr-ps5/issues/3)).
- **Sense vibration and adaptive triggers** should work on other firmware too, but are only tested on 13.60.
  Reports from any other firmware are welcome in the
  [issues](https://github.com/Papyszoo/botw-bettervr-ps5/issues).
- **Speed:** 1x VR resolution is the smoothest. At 1.25x, busy places such as Zora's Domain in the rain can
  dip to about 37-45 fps.
- **Eye tracking** needs to be on and calibrated in the PS5's Settings > Accessories > PS VR2.
- **Small visual glitches:** Link's body can flash for a frame while strafing, and world shadows can darken
  dialogue panels.
- **Questions and feedback:** [#2](https://github.com/Papyszoo/botw-bettervr-ps5/issues/2). What was tested
  in each build is in [docs/bettervr-ps5/STATUS.md](docs/bettervr-ps5/STATUS.md).

## Credits

- [BotW-BetterVR](https://github.com/Crementif/BotW-BetterVR) by Crementif (MIT), which the patches in
  `patches/bettervr` change; its licence is in
  [patches/bettervr/LICENSE-BetterVR](patches/bettervr/LICENSE-BetterVR). The Linux ports by
  ctrlaltdle, kebabskal and mitch030504 helped too.
- This is a fork of [PlayTendoh](https://github.com/premohq/PlayTendoh) (formerly PS5-ECAM), whose native
  Cemu and launcher it runs in.
- [premohq](https://github.com/premohq/PlayTendoh), [JMUtechnologies](https://github.com/JMUtechnologies)
  and the PS5-ECAM contributors: this fork is built on their work. See PS5-ECAM's own credits for the
  emulators, libraries and PS5 homebrew work it relies on.
- [Cemu](https://github.com/cemu-project/Cemu) by the Cemu team (MPL-2.0).
- The PS VR2 code in `third_party/hmd2` comes from the author's photo-splat-vr, with code from
  theghostonline's PS5VR and HLA-PSVR2 (GPL-3.0-or-later); the notices are in
  [third_party/hmd2/THIRD_PARTY_NOTICES.md](third_party/hmd2/THIRD_PARTY_NOTICES.md).
- [GameTDB](https://www.gametdb.com/) for game information (see [port/app/gametdb/NOTICE](port/app/gametdb/NOTICE)),
  and the [Lexend](https://github.com/googlefonts/lexend) authors for the font (SIL OFL 1.1).

## License

GPL-3.0-or-later, see [LICENSE](LICENSE). Files derived from Cemu keep Cemu's MPL-2.0, and the
BetterVR patches keep BetterVR's MIT notice. Other third-party components keep their own licenses.

The app's content ID and title text use the names they had from the start, for compatibility with
existing installs.

This is an independent homebrew project, not affiliated with or endorsed by Sony Interactive
Entertainment, Nintendo, or the Cemu, BetterVR or PS5-ECAM projects. "PlayStation", "PS5" and "PS VR2"
are trademarks of Sony Interactive Entertainment Inc.; "Wii U", "Nintendo Switch" and "The Legend of
Zelda" are trademarks of Nintendo. No firmware, keys, games or SDK material is included. It is
provided as is, without warranty, for use with hardware and games you own.
