# Whisper backend setup

SDIscribe (on the DeckLink Debian VM) sends audio chunks over HTTP to `whisper-server` (whisper.cpp). Set it up on **one** of the two hosts below.

## Option A: physical machine with NVIDIA GPU
1. Install the NVIDIA driver and CUDA toolkit (`nvidia-smi` and `nvcc --version` must both work).
2. `sudo ./install-whisper.sh gpu` (default model: `large-v3-turbo`; try `MODEL=large-v3` for max accuracy).
3. Expect ~2-4 s caption latency and RTF around 0.05-0.2.

## Option B: CPU-only VM (no GPU)
1. In the hypervisor set the VM CPU type to **host** (or enable AVX2/AVX512). Without these flags whisper is several times slower. Give it 8+ vCPUs if possible.
2. `sudo ./install-whisper.sh cpu` (default model: `small.en-q5_1`). If RTF is above ~0.6, drop to `MODEL=base.en-q5_1`; if there's headroom, try `MODEL=medium.en-q5_0`.
3. Expect ~4-8 s caption latency.

## Verify
```
./smoke-test.sh <whisper-host>:8080        # run from the DeckLink VM to also test the network path
```
It should print the JFK sample transcript and an RTF. Open TCP 8080 between the two machines only (firewall / VM network), as the server has no authentication.

## Operate
```
systemctl status whisper-server
journalctl -u whisper-server -f
```
Use `PORT=` and `THREADS=` env vars on install to change port/threads. Re-run the script to rebuild or switch models.

Notes: the scripts are unrun drafts (written on Windows, no Linux host available here); test on the target machine and tell me about any errors. Model names come from whisper.cpp's `download-ggml-model.sh`.
