# Your own music in the car

Your phone, or this computer, plays in the car you sit in. Everyone in that car hears it; people near it hear it muffled,
fading out over 35 m. Music sharing starts off.

## In the car

1. Start a song in a PC app or browser. Press **F2** and go to **Voice** with **Q/E** or **L1/R1**.
2. In **Music source**, choose **Music app or browser** for Edge. People nearby can hear every tab, including calls.
3. Select **My music** under **Car audio** and turn the game radio off using the game's station selector.
   **Game radio** pauses your song and lets you choose a station in the game.
4. Use **Up/Down** or the D-pad to reach **Playback**, **Next song** or **Previous song**.
   Press **Enter** or **Cross** to activate. **Esc** or **Circle** closes the menu.

Windows supplies the song title, artist and controls where supported. If Windows cannot identify one session
for the captured app, use the app's controls. The mod tries to mute that audio session if pausing fails.
**Car audio** and **Music source** persist in `%LOCALAPPDATA%\VIMP\music.ini` when the launcher replaces
`vimp.ini`. Explicit values in `vimp.ini` or the environment take priority.

| `vimp.ini` key | Default | |
|---|---|---|
| `car_music` | `0` | `1` your phone (Bluetooth), `2` the music program on this PC, `3` that or a browser |
| `my_music` | `1` | `1` My music, `0` Game radio |
| `music_volume` | `1` | how loud other players' music is (0 to 2) |
| `music_app` | empty | with `2` or `3`: only this program, by its whole name (`spotify`). A browser, or a program not in the list below, still needs `3`. Name no chat program |
| `music_device` | empty | with `1`: read this recording device (part of its name) and not a Bluetooth phone: a cable in the line input |

It needs voice chat on (`voice=1`): the others' music plays where voices do.

## Rules

- Only sitting in a car. On foot nothing is sent.
- The car's radio wins. With your radio on, your music is silent and you do not hear others' in your car. Each player's
  game has its own radio, so this goes by your own.
- One player's music a car: who plays already keeps it. Two at the same moment: the lower player number.
- The phone's or program's own volume sets how loud yours is.

## The phone

Pair it with this PC once (Windows Settings, Bluetooth). The PC is then the phone's speaker, as a car is. Windows plays it
to you; out of the car, or with the radio on, it is muted where it comes in, so the song goes on unheard. A mute of ours that a
crash left behind is undone the next time; one you set yourself in Windows stays.

## This computer

Only the program that plays music is read, never all of the PC's sound: a Discord call, the game and Windows' sounds are not
in it. Known: Spotify, Apple Music, iTunes, Amazon Music, Tidal, Deezer, YouTube Music, foobar2000, Winamp, MusicBee, AIMP, VLC,
and Windows' players. Browsers (Chrome, Edge, Firefox, Opera, Brave, Vivaldi) only with `3`, **Music app or browser**: a browser is
heard whole, whatever its tabs play, a call in one of them too. When you get out or turn the radio on, the program is paused, and goes on after, if it has
Windows' media controls.

Needs Windows 11, or Windows 10 from build 20348.

## Checking it without the game

`phone_test.exe 60 phone`, `phone_test.exe 60 pc` or `phone_test.exe 60 browser`, with a song playing: says what it found and how loud it is, once a
second. From second 20 to 25 it is silenced, as out of a car.

## How it works

`client/phone.cpp` reads the sound (Windows' AudioPlaybackConnection for the phone, process loopback for a program), 48 kHz
stereo, on a thread of its own. `client/voice.cpp` makes it Opus at 72 kbit/s in 20 ms frames; the game's thread sends them, MUSIC. The server passes each on as MUSIC_FROM to the
players within 45 m, if its sender is in a vehicle. `client/music.h` has the rules, and places each player's music for us.
