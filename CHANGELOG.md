# Changelog

## 1.0.1

- OUYA: on a USB drive the game files now lie in `Android/data/com.ast.infinityblade/files`, the same path as on the internal storage.
- OUYA: the folder `InfinityBlade` of version 1.0 is moved there at the first start, together with the saved games. No new import is needed. If it can't be
  moved, the game goes on using it where it is. A folder without game files, for example with only the IPA in it, stays where it is.
- OUYA: the game files are found on the internal storage and on the USB drive, no matter which of them the system gives to apps at the moment. If both
  have game files, the game goes on with the newest saved game.
- OUYA: the IPA is also found when it lies in the new folder on the USB drive.
- Please note: the system deletes the new folder when the app is uninstalled or its data are cleared, with the saved games and an IPA that lies in it. The
  old folder `InfinityBlade` stayed in that case. To keep your progress, copy the folder `Documents` and the file `settings.txt` somewhere else first.

## 1.0

First public release of the unofficial Android launcher for the iOS version of Infinity Blade. It needs your own IPA file (iOS version 1.4.3), no game
files are included.

- 32-bit and 64-bit: on 64-bit devices the app runs the 64-bit program of the game, the device doesn't have to support 32-bit apps. Older devices like the
  OUYA use the 32-bit program. A saved game works in both.
- Even 30 frames per second: every picture stays on the display for the same time. The game itself allows up to 35, which a display with 60 Hz can't
  show evenly. The speed of the game is the same. `fps=35` in `options.txt` brings the original limit back.
- The small button pictures only appear while the button does something at this very moment: fast forward only in films that can be skipped, shield,
  dodging, magic, super attack and potion only when they are possible. They fade in and out.
- The first lessons also show only the button that works at this moment, and the shield lesson can be done by holding the button.
- Fixed: the data of an opponent with element signs could not be closed with the controller.
- Fixed: A pressed right after a victory could open the page of an item. The ring now waits for the corner that turns the page.
- Fixed: moving a stick or touching the screen while the next section was loading from a slow drive (OUYA with a USB drive) could make Android close
  the game, because the next song was opened on the thread that receives the input. Songs and films are now opened on a thread of their own.
- Fixed: short pauses of about half a second between films, fights and sections, and now and then one of several seconds. The game stores its settings
  many times in a row and waited for the disk every time. They are now stored beside the game.
- Loading: the textures of the next section are read and unpacked beside the game as soon as it opens the files of that section. The picture still stops
  for a moment there, but shorter than before.
- Fixed: at the start the game could stand still for two seconds before the start screen came.
- Fixed: the option to invert the view turned left and right as well. It now turns only up and down, with touch and with the controller.
- Fixed: the right stick looked down when it was pushed up. It now looks up, like a swipe up, and the option to invert the view turns that around.
- Built for devices with memory pages of 16 KB as well, not tried on one yet.
- New app icon and a new picture for the OUYA menu.
- License: MIT.

## 0.2

- The start screen can be left with A (O on the OUYA) or Start.
- Finishing moves work with the sticks and the D-pad. The finish bonus counts.
- When a weak point of the enemy lights up in slow motion, A or a strike in any direction hits it.
- Small button pictures show which button does what: in fights, in films, for magic, for the potion and for the opponent's data. They have the letters
  O, U, Y, A on the OUYA and go away when the screen is touched.
- OUYA: tested. The game runs in 1280x720 at its own limit of 35 frames per second, in fights and in the castle. Start screen and menu texts are sharp.
- OUYA: the game files can be stored on a USB drive when there is not enough room inside.
- Fixed a crash on the first start after a new import.

## 0.1

First test version of the unofficial Android launcher for the iOS version of Infinity Blade.

- Runs the original iOS game (version 1.4.3) on Android 4.1 and newer. The device must support 32-bit apps.
- First start: choose your own IPA file. The game files are read from it and stored on the device. No game files are included in the app.
- The textures are converted during the import (DXT or ETC2, depending on the graphics chip). The pause when the next section loads went down from
  9 to 12 seconds to about half a second.
- An import that was broken off goes on where it was.
- Controller support in fights: strikes in twelve directions with the sticks or with the D-pad, shield, dodging, magic and super attack
  call the functions of the game directly.
- Controller support everywhere else: a ring marks what can be tapped. Lists, sliders, the inventory, the shop and the results after a fight work.
- Links to other products and the request for a rating are switched off, their shop pages are gone.
- No internet connection: shop, leaderboards, achievements and statistics are switched off.
