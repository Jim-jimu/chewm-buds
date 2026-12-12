# Chewm Buds

Chewm Buds senses jaw motion behind the ear. An ESP32 recognizes pairs of motion peaks and plays a configurable haptic pattern while bone-conduction audio continues. A companion service streams PCM audio and logs detector events for analysis.

[Project website](https://jinyike.dev/chewm-buds/) · [Rhythm demo](https://jinyike.dev/chewm-buds/#a-demo) · [Experiments](https://jinyike.dev/chewm-buds/#a-study) · [Project film](https://youtu.be/_Ot-NNSpUZw)

[Hardware connections](hardware/wiring.md) · [Firmware](firmware/chew_feedback_main/chew_feedback_main.ino) · [Recording service](server/bgm_server.js) · [Analysis](analysis/process_data.py)

Meixi Chen, Guanrong Lian, Yike Jin and Zhenchen Zhang developed Chewm Buds at Zhejiang University in spring 2026.

## How the detector works

The firmware requests linear acceleration from a BNO085 every 10 ms. It checks the acceleration magnitude, the change between consecutive vectors and the rise from the last sample. A pair of qualifying peaks spaced 320–900 ms apart generates an event. Larger movements clear pending peaks for 1.2 s. A detection starts a 1.8 s cooldown.

The event timestamp marks a detected movement pattern. A separate logger captures an IMU snapshot approximately once per second. The analysis reports intervals between detector events. The firmware supports four haptic modes and a choice of locally generated audio or PCM streamed from the companion service.

## Test without a board

Run from this directory with Node.js 22, Python 3.10+ and a C++11 compiler available as c++. No Python packages or music files are needed for these checks.

```sh
python3 tests/check.py
```

The test compiles the detector directly from the sketch with a simulated clock. It checks 1,101 peak intervals, cooldown and motion rejection. It then runs the service on a temporary loopback port, tests PCM output and passes two synthetic sessions through the dashboard generator. Use `--pipeline-only` to skip the C++ part.

## Run with hardware

1. Follow the [wiring map](hardware/wiring.md). The firmware starts local audio on boot. Set the amplifier to minimum for bench testing.
2. Open the sketch in Arduino IDE with the ESP32 Arduino core, Adafruit BNO08x and Adafruit DRV2605 libraries and their dependencies installed. Copy `config.example.h` to `config.h` in the sketch folder. Set local Wi-Fi credentials and the recording computer’s LAN address.
3. Start the service below on a trusted local network. Set HOST to the recording computer’s actual LAN address. The default host is loopback for local testing. The firmware defaults to port 8000.
4. Flash the sketch, open the serial monitor at 115200 baud and choose the trial settings. The controls below are case sensitive.

```sh
node server/bgm_server.js
```

For an ESP32 connecting over Wi-Fi, supply the bind address using the shell environment, for example `HOST="$LAN_ADDRESS" node server/bgm_server.js` after setting LAN_ADDRESS. The HTTP endpoints are for a private lab network.

| Serial input | Action |
| --- | --- |
| h | Show status and controls |
| n | Start the local audio sweep |
| V0 / V1 / V2 / V3 | Haptics off, light tap, double tap or stronger tap |
| l | Test the selected pattern |
| x | Start a recording or stop the active recording |
| o | Switch between audio-only mode at boot and motion detection |
| 1–5 / m | Use an optional local track served by the computer |
| p | Pause or resume playback |

For a local-audio trial, send `n`, `V2`, `x`, then `o` as separate commands from the boot state. Send `x` again to finish. The detector and local sound run on the ESP32. The service handles recording.

The optional network tracks come from `server/bgm/`. Set the TRACKS array to files you have permission to use and install FFmpeg to generate the 22,050 Hz signed stereo PCM cache. The local sweep and the test-tone endpoint work without those files.

## Inspect a session

```sh
python3 analysis/process_data.py
```

This reads completed sessions from `server/experiment_logs/`. An alternate log folder can be supplied as the first argument. Each session uses `summary.json`, `imu_samples.csv` and `chew_events.csv`. Open the generated `analysis/chew_analysis_dashboard.html` to explore traces and event intervals. This original Chinese dashboard loads Chart.js from a CDN. Installing Matplotlib also enables optional PNG exports. Local configuration, session files, generated reports and media are excluded from version control.

## Evaluation

Ten healthy volunteers completed two within-subject experiments. One paired five sound settings with two food textures, and the other paired two sound settings with four haptic modes. Together they covered 180 trials.

## Preview the project page

GitHub Pages serves the static site from [docs](docs) on the main branch. To preview it locally, run the following command from the repository root and open [the local site](http://127.0.0.1:8001/).

```sh
python3 -m http.server 8001 --bind 127.0.0.1 --directory docs
```

The interactive demo visualizes the detector and haptic timing. The physical prototype plays masking audio through a separate bone-conduction transducer.
