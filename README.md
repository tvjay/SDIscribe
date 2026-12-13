# SDIscribe

Live captions from SDI audio. SDIscribe takes the audio embedded in an SDI signal through a
Blackmagic DeckLink card, sends the channels you choose to a [Whisper](https://github.com/ggml-org/whisper.cpp)
speech-to-text server, and shows the captions in a web page in near real time.

- English transcription (uses `language=en`, works best with `.en` models)
- Web page with level meters for up to 16 embedded channels, input and channel-count selection,
  channel presets (single channels and pairs), and gain
- Whisper can run on the same machine or any other machine; set its address on the web page
- Captions are saved per day as `.log` and `.srt`; the page can download `.txt` and `.srt`
- No dependencies beyond a C++17 compiler and the DeckLink SDK headers (plain HTTP server, plain HTTP client)

```
SDI -> DeckLink card -> SDIscribe -> chunks of speech -> whisper-server (GPU or CPU) -> captions in the browser
```

## Requirements

- Linux with the Blackmagic Desktop Video driver installed and a DeckLink card with audio input
- The Blackmagic DeckLink SDK (headers only; not included here, download it from Blackmagic)
- `g++` with C++17 support
- A reachable `whisper-server` from [whisper.cpp](https://github.com/ggml-org/whisper.cpp). `whisper-setup/` has an
  installer and a smoke test (see its README)

## Build

```sh
DECKLINK_SDK_DIR=/path/to/LinuxSDK ./build.sh     # default: $HOME/LinuxSDK
```

This builds `build/sdiscribe` (the app) and `build/sdiscribe_test` (prints per-channel levels and can dump WAV files;
`--list` shows the cards). There is also a `CMakeLists.txt`.

## Run

```sh
./build/sdiscribe --port 8300 --device 1 --backend http://127.0.0.1:8080
```

Open `http://<host>:8300/`. Inputs are numbered from 1 (see `./build/sdiscribe_test --list`).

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

The Whisper address can also be changed on the page ("Whisper server"). It is checked first, then saved in the
settings file, and the saved address wins over `--backend` at the next start.

There is no login. Keep the web page and the Whisper port on a trusted network.

## Run at boot (systemd)

```ini
[Unit]
Description=SDIscribe
After=network-online.target

[Service]
User=youruser
WorkingDirectory=/opt/sdiscribe
ExecStart=/opt/sdiscribe/build/sdiscribe --port 8300 --device 1 --channels 2 --backend http://127.0.0.1:8080 --log-dir /opt/sdiscribe/captions
Restart=always
RestartSec=5

[Install]
WantedBy=multi-user.target
```

## Speed

Whisper takes a roughly fixed amount of time per chunk, so a GPU matters. Measured with `small.en` (q5_1): about
0.9 s per chunk on a Quadro K2200, about 3 s on 8 CPU cores. If Whisper falls behind, SDIscribe merges waiting chunks
into one request, and the page shows how many chunks were dropped if it still cannot keep up.

## Notes

DeckLink and Blackmagic are trademarks of Blackmagic Design. Whisper is from OpenAI; whisper.cpp is by Georgi Gerganov
and contributors. This project is not affiliated with them.
