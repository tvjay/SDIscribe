// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 tvjay
// DeckLink SDI capture: embedded audio -> AudioCallback.
// Written against the Blackmagic DeckLink SDK 12+ Linux API (IDeckLinkInput, format detection).
#include <atomic>
#include <cstdio>
#include <cstring>

#include "DeckLinkAPI.h"
#include "audio_source.h"

namespace {

class DeckLinkSource : public AudioSource, public IDeckLinkInputCallback {
 public:
  DeckLinkSource(int deviceIndex, int channels) : deviceIndex_(deviceIndex), channels_(channels) {}
  ~DeckLinkSource() override { stop(); }

  bool start(AudioCallback cb) override {
    cb_ = std::move(cb);

    IDeckLinkIterator* it = CreateDeckLinkIteratorInstance();
    if (!it) {
      fprintf(stderr, "DeckLink drivers not found (is Desktop Video installed and the card visible in this VM?)\n");
      return false;
    }
    IDeckLink* dev = nullptr;
    for (int i = 0; it->Next(&dev) == S_OK; ++i) {
      if (i == deviceIndex_) break;
      dev->Release();
      dev = nullptr;
    }
    it->Release();
    if (!dev) {
      fprintf(stderr, "DeckLink input %d not found (use --list)\n", deviceIndex_ + 1);
      return false;
    }
    device_ = dev;

    if (device_->QueryInterface(IID_IDeckLinkInput, (void**)&input_) != S_OK) {
      fprintf(stderr, "Device has no capture (input) interface\n");
      return false;
    }
    input_->SetCallback(this);

    // Start with a placeholder mode; format detection switches to the real input format.
    BMDDisplayMode mode = bmdModeHD1080i5994;
    if (input_->EnableVideoInput(mode, bmdFormat8BitYUV, bmdVideoInputEnableFormatDetection) != S_OK) {
      fprintf(stderr, "EnableVideoInput failed (card in use by another app, or no input support)\n");
      return false;
    }
    if (!enableAudio()) return false;
    if (input_->StartStreams() != S_OK) {
      fprintf(stderr, "StartStreams failed\n");
      return false;
    }
    running_ = true;
    return true;
  }

  void stop() override {
    running_ = false;
    if (input_) {
      input_->StopStreams();
      input_->DisableAudioInput();
      input_->DisableVideoInput();
      input_->SetCallback(nullptr);
      input_->Release();
      input_ = nullptr;
    }
    if (device_) {
      device_->Release();
      device_ = nullptr;
    }
  }

  // --- IDeckLinkInputCallback ---
  HRESULT VideoInputFrameArrived(IDeckLinkVideoInputFrame* video, IDeckLinkAudioInputPacket* audio) override {
    if (video) {
      int sig = (video->GetFlags() & bmdFrameHasNoInputSource) ? 0 : 1;
      if (lastSignal_.exchange(sig) != sig) {
        fprintf(stderr, sig ? "[decklink] signal present\n" : "[decklink] no input signal\n");
        if (onSignal) onSignal(sig == 1, "");
      }
    }
    if (audio && cb_) {
      void* bytes = nullptr;
      if (audio->GetBytes(&bytes) == S_OK && bytes) {
        cb_(static_cast<const int16_t*>(bytes), (size_t)audio->GetSampleFrameCount(), channels_);
      }
    }
    return S_OK;
  }

  HRESULT VideoInputFormatChanged(BMDVideoInputFormatChangedEvents, IDeckLinkDisplayMode* mode,
                                  BMDDetectedVideoInputFormatFlags flags) override {
    if (!mode || !input_) return S_OK;
    BMDPixelFormat pf = (flags & bmdDetectedVideoInputRGB444) ? bmdFormat10BitRGB : bmdFormat8BitYUV;
    // The card can re-report the same format repeatedly; restarting the streams each time would chop up the audio.
    if (mode->GetDisplayMode() == curMode_ && pf == curPf_) return S_OK;
    curMode_ = mode->GetDisplayMode();
    curPf_ = pf;
    fprintf(stderr, "[decklink] input format changed: %ldx%ld\n", (long)mode->GetWidth(), (long)mode->GetHeight());
    const char* nm = nullptr;
    std::string fmtName;
    if (mode->GetName(&nm) == S_OK && nm) {
      fmtName = nm;
      free((void*)nm);
    }
    if (onSignal) onSignal(true, fmtName);
    input_->PauseStreams();
    input_->EnableVideoInput(mode->GetDisplayMode(), pf, bmdVideoInputEnableFormatDetection);
    input_->FlushStreams();
    input_->StartStreams();
    return S_OK;
  }

  // --- COM boilerplate (object lifetime is managed by unique_ptr, not refcount) ---
  HRESULT QueryInterface(REFIID, LPVOID*) override { return E_NOINTERFACE; }
  ULONG AddRef() override { return 1; }
  ULONG Release() override { return 1; }

 private:
  bool enableAudio() {
    // Cards differ in supported channel counts; try the requested count, then fall back.
    const int tries[] = {channels_, 16, 8, 2};
    for (int ch : tries) {
      if (input_->EnableAudioInput(bmdAudioSampleRate48kHz, bmdAudioSampleType16bitInteger, ch) == S_OK) {
        if (ch != channels_) fprintf(stderr, "[decklink] %d audio channels not supported, using %d\n", channels_, ch);
        channels_ = ch;
        return true;
      }
    }
    fprintf(stderr, "EnableAudioInput failed for 16/8/2 channels\n");
    return false;
  }

  int deviceIndex_;
  int channels_;
  AudioCallback cb_;
  IDeckLink* device_ = nullptr;
  IDeckLinkInput* input_ = nullptr;
  std::atomic<bool> running_{false};
  std::atomic<int> lastSignal_{-1};
  BMDDisplayMode curMode_ = bmdModeHD1080i5994;  // what EnableVideoInput was last called with
  BMDPixelFormat curPf_ = bmdFormat8BitYUV;
};

}  // namespace

std::unique_ptr<AudioSource> makeDeckLinkSource(int deviceIndex, int channels) {
  return std::make_unique<DeckLinkSource>(deviceIndex, channels);
}

void listDeckLinkDevices() {
  IDeckLinkIterator* it = CreateDeckLinkIteratorInstance();
  if (!it) {
    fprintf(stderr, "DeckLink drivers not found\n");
    return;
  }
  IDeckLink* dev = nullptr;
  int n = 0;
  while (it->Next(&dev) == S_OK) {
    const char* name = nullptr;
    if (dev->GetDisplayName(&name) == S_OK && name) {
      printf("%d: %s\n", n + 1, name);  // numbered from 1
      free((void*)name);
    }
    dev->Release();
    ++n;
  }
  if (n == 0) printf("no DeckLink devices found\n");
  it->Release();
}

std::vector<std::string> deckLinkDeviceNames() {
  std::vector<std::string> names;
  IDeckLinkIterator* it = CreateDeckLinkIteratorInstance();
  if (!it) return names;
  IDeckLink* dev = nullptr;
  while (it->Next(&dev) == S_OK) {
    const char* name = nullptr;
    if (dev->GetDisplayName(&name) == S_OK && name) {
      names.emplace_back(name);
      free((void*)name);
    } else {
      names.emplace_back("DeckLink");
    }
    dev->Release();
  }
  it->Release();
  return names;
}
