# Infinity Blade (iOS) for Android and OUYA

Unofficial Android launcher for the iOS version of the first **Infinity Blade**. It loads the original game code from **your own IPA file** and
replaces the Apple system functions with Android ones. The game is not emulated and not rebuilt.

![OS](https://img.shields.io/badge/Android-4.1%2B-green)
![Architecture](https://img.shields.io/badge/architecture-32bit%20%2F%2064bit-orange)
![Controls](https://img.shields.io/badge/Controls-Gamepad%20%2F%20Touch-blueviolet)
![AI](https://img.shields.io/badge/AI-assisted%20coding-6e7781)

[![Join The Lair on Discord](https://img.shields.io/badge/Discord-The%20Lair-5865F2?logo=discord&logoColor=white)](https://discord.gg/AB3WVBqD5G)

> [!IMPORTANT]
> **You need your own copy of the game.** Nothing here contains the game, and this project does not offer, link to or help to find it. Please
> don't share the files the app makes from your copy.

<p align="center">
  <img src="screenshots/castle.jpg" width="32%" alt="The way to the castle, the ring marks the next place">
  <img src="screenshots/first-fight.jpg" width="32%" alt="The first fight in front of the castle">
  <img src="screenshots/troll.jpg" width="32%" alt="Fight against a troll, with the small button pictures">
</p>

## Features

- Runs the original iOS game code (Unreal Engine 3): the 64-bit program of the game on 64-bit devices, the 32-bit one on older devices like the OUYA
- Written for Android 4.1 and newer, with the **OUYA** in mind
- One-time import of the game files from your IPA. The textures are converted for the graphics chip of the device, so nothing has to be converted
  while you play
- Full controller support: fights, magic, the way through the castle and all menus
- Small pictures of the buttons, shown only while the button does something: O, U, Y, A on the OUYA, X, Y, A, B elsewhere
- Even 30 frames per second, in step with the display. The original limit of 35 can be switched on
- The game's own touch controls. You can switch between touch and controller at any time
- If the OUYA is short of space, the game files go to a USB drive
- No internet connection: shop, leaderboards, achievements and statistics of the original are switched off, and so are the links to other products

## Where it stands

As of version 1.0:

| Part | State |
|---|---|
| Import of the IPA | Works on the Retroid Pocket Flip 2 (less than a minute) and on the OUYA (4 minutes, onto a USB drive). An import that was broken off goes on where it was |
| Opening fight, castle, God King, next bloodline | Works. A test that plays by itself also got past the God King, through the ending and the credits. **Nobody has played the whole game by hand yet** |
| Arena (survival) | Works without internet, also with the controller |
| 64-bit program | Tested on the Retroid only: import, saving, fights with the controller and with touch, magic, super attack, first round of the arena, inventory, shop and options. The test that plays by itself went from the middle of the castle past the God King to the credits in 15 minutes without a crash. A saved game goes on in the 32-bit and in the 64-bit program. Other 64-bit devices, also those without 32-bit apps, are not tested |
| Fights with a controller | Strikes, combos, parrying, shield, dodging, magic, super attack and finishing moves work |
| Character, inventory, shop, options | Work with the controller |
| Films | Fast forward works wherever the original allows it. Hold the button: a short press only skips about a second. In the last scene the game asks first whether you really want to skip |
| Saving | Works, the game goes on in the same place after a restart |
| Touch | Works: strikes, parrying, shield, dodging, magic, super attack, finishing moves, fast forward, walking, looking around, inventory, shop and pause were tried with touch only. A long game by touch only is not tested |
| OUYA | Import, first fights, saving and going on after a restart work. Tested with the signals of the OUYA controller, not yet in a long game |
| Graphics chips without DXT textures (Mali and others) | The conversion to ETC2 is tested on the Retroid only |
| Online multiplayer, achievements, leaderboards | Not available |

### Speed

| Device | Frames per second |
|---|---|
| Retroid Pocket Flip 2 (Android 13), 1920x1080 | 30, every picture stays for exactly two refreshes of the display. When the next section loads, the picture stops for up to half a second |
| OUYA (Android 4.1), 1280x720 | 30, every picture stays for exactly two refreshes of the display, in fights and in the castle. Pages full of text at the start run at 18 to 25. The start of the game, a new bloodline and a section that is reached with fast forward can take 4 to 7 seconds to load, the picture stands still meanwhile |

The original limits itself to 35 frames per second. A display with 60 Hz can't show that evenly, so the app uses 30. The game runs at the same
speed either way. If you prefer the original limit, change `fps=30` to `fps=35` in the file `options.txt`, which the app writes into the folder with
the game files (`Android/data/com.ast.infinityblade/files`, see [First start](#first-start)), and start the app again.

## Requirements

- An ARM device, 32-bit or 64-bit, with Android 4.1 or newer and OpenGL ES 2.0
- About 1.1 GB of free space, plus room for the IPA itself during the import if it is not on a USB drive
- A game controller or a touchscreen
- Your own IPA file of Infinity Blade, **iOS version 1.4.3**

An IPA that is encrypted by the App Store can't be used. The app checks the file and tells you.

## First start

1. **Copy your IPA file to the device**, for example to the `Download` folder. On the OUYA, a USB drive is best.
2. **Install the APK and start the app.** It looks for the file by itself. If it is not listed, pick it yourself (Android 4.4 and newer).
3. **Wait for the import.** After that the game starts.

The import happens only once. The IPA is not needed afterwards and can be removed from the device.

The game files and your saved games are stored in `Android/data/com.ast.infinityblade/files` on the internal storage. If there is not enough room on
the OUYA, they go to the same path on the USB drive. If both have game files, the game goes on with the newest saved game. Version 1.0 used the folder
`InfinityBlade` on the USB drive. Newer versions move it to the new place at the first start, with your saved games.

> [!WARNING]
> The system deletes this folder when you uninstall the app or clear its data, on the USB drive of the OUYA too, with your saved games and an IPA that
> lies in it. To keep your progress, copy the folder `Documents` and the file `settings.txt` somewhere else first.

## Controls

| Button | OUYA | In a fight | On the way |
|---|---|---|---|
| Left stick, right stick | the same | Strike in this direction, also to parry | Left: move the ring, right: look around |
| D-pad | D-pad | Strike in this direction, also to parry | Move the ring |
| A | O | Hold: shield | Tap what the ring marks |
| B | A | Hold: shield | |
| A or B, held | O or A, held | | Fast forward in a film, while the arrows are shown at the bottom right |
| X | U | Magic, then X, A or B for the spell | Potion: the first press shows it, the second drinks it |
| Y | Y | Super attack | Show or hide the opponent's data |
| L1 or L2, R1 or R2 | the same | Dodge to the left, to the right | |
| Start | Menu | Pause | Pause |

In the menus: D-pad or left stick moves the ring, A selects, B goes back. A on an item in the inventory puts it on. In the shop, A first moves the
ring to the button that buys the item, so nothing is bought by accident.

The ring and the small button pictures disappear when you touch the screen and come back with the controller. A button picture is only there while
the button does something: no arrows and no button in films that can't be skipped, no shield button when the shield is broken, and so on.

### Touch

| Touch | What it does |
|---|---|
| Swipe over the picture | Strike in this direction. Against the direction of the opponent's strike: parry |
| Hold the shield at the bottom | Shield |
| Tap the arrows at the bottom left and right | Dodge |
| Tap the round sign at the top left | Super attack, when it is loaded |
| Tap the round sign at the top right, then draw the sign of the spell | Magic, when it is loaded |
| Tap a ring in the picture | Walk there, or start the fight |
| Swipe on the way | Look around |
| Hold a finger on the picture | Fast forward in a film, while the arrows are shown at the bottom right |
| Tap the tab at the top | Pause, character, options |

## Building

You need the Android SDK (platform 36), NDK 23.2.8568313, CMake 3.22.1 and JDK 17 or newer. This NDK is the last one that supports Android 4.1.

```
./gradlew assembleRelease
```

The result is not signed. `assembleDebug` makes a signed one with test commands and a longer log.

## Legal

This is a non-commercial fan project. It is not affiliated with, endorsed by or sponsored by Epic Games or Chair Entertainment.

Infinity Blade is a trademark of Epic Games. The game, its code, art, music and sound belong to their owners. They are named here only to say which
game and which devices this project is about.

## License

The project's own source code: [MIT](LICENSE).

The license does not cover the game, its files, its trademarks or pictures that show Infinity Blade artwork, such as the app icons and the screenshots.
