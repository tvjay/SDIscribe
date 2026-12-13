# SDIscribe

Live captions from SDI audio. SDIscribe takes the audio embedded in an SDI signal through a
Blackmagic DeckLink card, sends the channels you choose to a [Whisper](https://github.com/ggml-org/whisper.cpp)
speech-to-text server, and shows the captions in a web page in near real time.

> **Status: early development (0.1.x).** It works and is in daily use on one system, but expect rough edges and changes.

![SDIscribe web page: 16 channel meters, channel presets, Whisper server box and live captions](docs/screenshot.png)

On a live SDI input (2 channels, CPU and GPU load in the header):

![SDIscribe on a live DeckLink input: signal present, CPU and GPU meters, captions](docs/screenshot-live.png)

- English transcription (uses `language=en`, works best with `.en` models)
- Level meters for up to 16 embedded channels; tick the channels to transcribe, or use the presets
  (single channels and pairs: 1 + 2, 3 + 4 ... 15 + 16); gain control for quiet audio
- Input and channel-count (2, 8 or 16) selection on the page; inputs are numbered from 1
- CPU and GPU load meters in the header, so you can see how hard the machine is working
- Whisper can run on the same machine or any other machine; set its address on the page
- Captions are saved per day as `.log` and `.srt`; the page downloads `.txt` and `.srt` (real time of day, or from 0)
- Dependency-free C++17 (plain HTTP server and client); one small package

```
SDI -> DeckLink card -> SDIscribe -> chunks of speech -> whisper-server (GPU or CPU) -> captions in the browser
```

## Install (Debian 13 or newer, amd64)

You need a computer with a Blackmagic DeckLink card, the **Blackmagic Desktop Video** driver
([download from Blackmagic](https://www.blackmagicdesign.com/support/)), and an SDI source with embedded audio.

1. Download `sdiscribe_<version>_amd64.deb` from the [Releases page](https://github.com/tvjay/SDIscribe/releases).
2. Install it (this also starts the service and enables it at boot):

   ```sh
   sudo apt install ./sdiscribe_0.1.2_amd64.deb
   ```

3. Open `http://<your computer>:8300/` in a browser. You will see the meters and the audio channels.
4. Captions need a Whisper server. If you do not have one, the package includes an installer:

   ```sh
   sudo sdiscribe-install-whisper cpu      # any computer (a CPU is slower)
   sudo sdiscribe-install-whisper gpu      # NVIDIA card with the CUDA toolkit installed
   sudo sdiscribe-whisper-test 127.0.0.1:8080   # optional: transcribes a sample and prints the speed
   ```

   Then type the Whisper server's address in the **Whisper server** box on the page and press Apply
   (`127.0.0.1:8080` if Whisper runs on the same computer).

Settings (port, input number, channels, gain) are in `/etc/sdiscribe/sdiscribe.conf`. After editing, run
`sudo systemctl restart sdiscribe`. Captions and the settings saved from the page are kept in `/var/lib/sdiscribe`.
Logs: `journalctl -u sdiscribe -f`. To remove: `sudo apt remove sdiscribe` (your captions stay in `/var/lib/sdiscribe`).

Other Linux systems with a recent glibc probably work too (the package was built and tested on Debian 13), or build from source below.

## Using it

- **Input**: the DeckLink input, counting from 1. An input another program is using cannot be opened.
- **Audio**: how many embedded channels to capture (2, 8 or 16). Only that many meters are shown.
- **Channels**: tick the channels to transcribe; ticked channels are mixed together. Watch the **Mix** meter: it should
  peak around -20 to -10 dB while someone speaks. Use **Gain** to raise a quiet source.
- **Whisper server**: where `whisper-server` runs, `host:port`. The address is checked before it is used, then saved.
- **Captions**: the most recent 50 lines scroll in the window; everything is saved to the daily files. **Download .srt**
  uses the real time of day (the same clock as the files in `/var/lib/sdiscribe/captions`); **.srt from 0** starts the
  first caption at 00:00:00.

There is no login. Keep the page and the Whisper port on a trusted network.

## Build from source

Requirements: `g++` with C++17, and the Blackmagic DeckLink SDK headers (not included; download the SDK from
Blackmagic).

```sh
DECKLINK_SDK_DIR=/path/to/LinuxSDK ./build.sh       # default: $HOME/LinuxSDK
./build/sdiscribe --port 8300 --device 1 --backend http://127.0.0.1:8080
```

This builds `build/sdiscribe` (the app) and `build/sdiscribe_test` (prints per-channel levels and can dump WAV files;
`--list` shows the cards). There is also a `CMakeLists.txt`. To build the package yourself:
`DECKLINK_SDK_DIR=/path/to/LinuxSDK VERSION=0.1.2 packaging/build-deb.sh` (output in `build/`).

| Option | Meaning |
| --- | --- |
| `--port N` | Web page port (default 8300) |
| `--device N` | DeckLink input number, from 1 |
| `--channels 2\|8\|16` | Embedded audio channels to capture (also selectable on the page) |
| `--gain dB` | Boost applied to the selected channels before Whisper (0 to 60) |
| `--backend URL` | Where `whisper-server` runs, for example `http://192.168.1.20:8080` |
| `--max-seg S` | Longest chunk sent to Whisper, in seconds (3 to 15, default 7). Shorter means lower delay, more mid-sentence cuts |
| `--log-dir DIR` | Save captions to `DIR/captions-YYYY-MM-DD.log` and `.srt` |
| `--settings FILE` | Where settings changed on the page are kept (default `sdiscribe.conf`) |
| `--wav FILE` | Play a 48 kHz 16-bit WAV file instead of a card, for testing without hardware |
| `--version`, `--help` | Version and usage |

The Whisper address set on the page is saved in the settings file, and the saved address wins over `--backend` at the
next start (delete the settings file to go back to `--backend`).

## Speed

Whisper takes a roughly fixed amount of time per chunk, so a GPU matters. Measured with `small.en` (q5_1): about
0.9 s per chunk on a Quadro K2200, about 3 s on 8 CPU cores. If Whisper falls behind, SDIscribe merges waiting chunks
into one request, and the page shows how many chunks were dropped if it still cannot keep up.

## License

SDIscribe is free software under the [GNU General Public License v3.0 or later](LICENSE). You may use, study,
modify and share it. If you distribute it (or a modified version), you must keep this license, give the recipients the
source code, and release your changes under the same license.

## Notes

DeckLink and Blackmagic are trademarks of Blackmagic Design. Whisper is from OpenAI; whisper.cpp is by Georgi Gerganov
and contributors. This project is not affiliated with them.
