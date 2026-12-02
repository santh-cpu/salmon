#  salmon

Guitar Tuner that lives in your Terminal and actually works

Mic-assisted and accurate Tuner for the Terminal
Completely offline and portable (as portable as your machine atleast)

pluck a string. it listens and tells you what to do. that's it, go tune your guitar

<img width="1582" height="959" alt="salmon tuner in action" src="https://github.com/user-attachments/assets/95a3e72e-4785-42c1-a42b-b0b5b5568f18" />

-----

## Why salmon

salmon uses **two complementary detectors**. **YIN** works out *which* pitch is being played: it looks at the whole waveform, so it still finds the right note when the fundamental is weak and an overtone is the loudest thing in the spectrum (common on the low strings, and on laptop mics that roll off the bass). A **zero-padded FFT** then *measures* that pitch from the strongest low-order harmonic of the note (the highest-amplitude partial, divided by its harmonic number), which is accurate to a fraction of a cent. YIN alone is pulled sharp by string inharmonicity; a spectral peak isn't. a reading is only shown when the spectrum confirms YIN's pitch (within 25 cents).

on top of that, a **Kalman Filter** smooths the output over time so the display doesn't flicker around when detecting small disturbances.

the Audio Thread runs on a **Lock-free Ring Buffer** so the mic capture and the pitch processing never wait on each other. most naive implementations use a mutex here, which means the audio thread can stall mid-capture while processing catches up. that stall is a dropped sample. enough dropped samples and the pitch reading gets inaccurate. the Ring Buffer lets both threads run independently at full speed.

-----

## Quick Start

### macOS

#### App 
(recommended, fullscreen for optimal tuning experience)
```bash
brew install --cask santh-cpu/salmon/salmon
```

#### CLI
(as a CLI tool, then call `salmon` anywhere)

```bash
brew install santh-cpu/salmon/salmon
```

### Linux

```bash
git clone https://github.com/santh-cpu/salmon.git
cd salmon
sudo apt install g++ portaudio19-dev libfftw3-dev
g++ -O3 -std=c++20 src/*.cpp -o salmon -Iinclude -lportaudio -lfftw3 -lpthread -lm
./salmon
```

### Windows (CMake)

```bash
vcpkg install portaudio fftw3

git clone https://github.com/santh-cpu/salmon.git
cd salmon && mkdir build && cd build
cmake .. && cmake --build .
./salmon
```

-----

## Controls

|key      |does                     |
|---------|-------------------------|
|`n` / `p`|next / previous preset   |
|`0`      |auto-detect mode         |
|`1`–`8`  |lock to a specific string|
|`c`      |create a Custom Tuning   |
|`r`      |reset                    |
|`q`      |quit                     |

-----

## Custom Tunings

<img width="1582" height="959" alt="custom tuning input" src="https://github.com/user-attachments/assets/7e1dfd30-46e5-49c3-8c80-efc194bc64cf" />

press `c` and type a name followed by the notes you want, like:

```
skinnylove C2 G2 E3 G3 C4 C4
```

-----

## Technical Highlights

- **YIN**: decides which pitch (and which octave) is being played. also catches its own two classic mistakes: if it lands an octave too high, a real peak at half the frequency overrides it; if it lands an octave too low, missing odd harmonics give it away
- **Spectral measurement**: 4x zero-padded FFT with log-parabolic peak interpolation. it measures the lowest harmonic that is within 6 dB of the strongest one (the strongest has the best SNR, but higher harmonics are pushed sharp by inharmonicity). a peak must stand 12 dB above the local noise floor to count
- **Cross-validation**: YIN picks the note, the spectrum has to find real harmonics at that pitch. if it can't, salmon stays quiet rather than guessing
- **Hum notch filter**: narrow notches at 50/60 Hz and their first harmonics, applied before detection. partials that sit on a notch skirt are skipped in the measurement
- **Adaptive ambient floor (no fixed noise gate)**: salmon learns the room's background level and only reports a note that rises 6 dB above it. there is no fixed dB threshold, so a quiet low string still registers in a quiet room, while steady hum or fan noise is learned and ignored
- **Settle delay**: the first ~140 ms after a pluck are skipped, because the analysis window is only partly filled and low strings read up to ~20 cents off
- **Kalman Filter**: smooths pitch over time. responsive to real changes, resistant to jitter
- **Hann Window + Overlap-add**: standard DSP trick to keep spectral analysis clean at frame boundaries
- **Lock-free SPSC Ring Buffer**: the Audio Capture thread and the processing thread never block each other

-----

credit: got a little help with the difficult [DSP](https://publications.hnu.de/3642/1/Bachelorthesis.pdf) math \>w<
