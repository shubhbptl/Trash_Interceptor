# Trash Interceptor

A robot trash bin that looks up, spots thrown trash, and drives to get under it.

<p align="center">
  <img src="docs/robot.jpg" alt="The robot: a white bucket with a camera on its rim, on four mecanum wheels" height="300">
  <img src="docs/inside_robot.png" alt="Inside the robot" height="300">
  <img src="docs/software.png" alt="Inside the robot" height="300">
</p>


An ESP32-S3 with an upward-facing camera streams video over its own Wi-Fi network to a Mac. The Mac finds the object with a YOLO26 model, works out where the bin needs to be, and sends wheel commands back.

Built as my final project for COMP 4520 Robot Design (UMass Lowell, Fall 2026).

**Demo video:** [Demo Link](https://drive.google.com/file/d/1_IaU2pkux6mvk9BwsOK5JaYXgjzZISU5/view?resourcekey)

## Status

| Part | State |
|---|---|
| Camera streaming to the Mac | Working |
| Wheel control over Wi-Fi, with a speed loop and gyro heading hold | Working |
| Follow mode: drive under a detected object | Working |
| Catch mode: predict where a thrown object lands | Experimental |
| Detecting real trash | The current model only knows one test object, an orange plate |

## How it works

```
 ESP32-S3 camera board                       Mac (Apple Silicon)
┌───────────────────────┐  JPEG, UDP 5006  ┌──────────────────────────┐
│ OV2640 camera         │ ───────────────▶ │ follow.py                │
│ Wi-Fi access point    │                  │  YOLO26 (Core ML)        │
│ MPU6050/6500 gyro     │ ◀─────────────── │  aim and speed control   │
└───────────┬───────────┘  wheels, UDP 5010└──────────────────────────┘
            │ UART 115200
            ▼
   Yahboom 4-channel motor board (STM32) ──▶ 4 mecanum wheels
```

The vision runs on the Mac and the Apple Neural Engine. The robot only streams frames and drives.

## Hardware

- ESP32-S3 camera board (ESP32-S3-EYE / Freenove pin layout, octal PSRAM, 16 MB flash)
- OV2640 camera with a wide-angle lens, mounted on the bin rim, facing up
- Yahboom 4-channel motor driver board (STM32)
- 4 × JGB37-520 12 V gear motors (18.8:1 gearbox, about 530 rpm) with encoders
- 4 × 80 mm mecanum wheels (235 mm left to right, 180 mm front to back)
- MPU6050 or MPU6500 gyro (GY-521 board)
- 1 × DRV8871 motor driver (see the front-right wheel note below)
- 3D-printed chassis, PCB plate, camera and ESP32 holders, bucket and bucket pillars
- 12 V supply and a power switch

### Wiring on the camera board

| Connection | GPIO |
|---|---|
| Camera XCLK / SDA / SCL | 15 / 4 / 5 |
| Camera D7 to D0 | 16, 17, 18, 12, 10, 8, 9, 11 |
| Camera VSYNC / HREF / PCLK | 6 / 7 / 13 |
| Motor board UART TX / RX | 1 / 2 |
| Gyro SDA / SCL (VCC to 3.3 V) | 41 / 42 |
| DRV8871 IN1 / IN2 | 47 / 45 |

Camera boards differ, so check the camera pins against yours before flashing.

**Front-right wheel:** on this build, channel 2 of the motor board stopped working, so that motor is driven by a DRV8871 from the camera board. Its encoder stays connected to the motor board. If all four channels work on yours, set `FR_DRV` to `0` in `motor_bridge.c`.

## Repository layout

| Path | What it is |
|---|---|
| `firmware/bin_s3/` | Camera board: Wi-Fi, video stream, motor bridge, gyro |
| `firmware/motor_s3/` | Alternative design: a second ESP32-S3 driving four DRV8871s. Not used by the current setup |
| `mac/follow.py` | Main program: camera, detection, control, driving |
| `mac/catch.py` | Landing-point prediction for thrown objects |
| `mac/motor_link.py` | Wheel control library and motor test tool |
| `mac/run_bin.sh` | Checks AWDL and Wi-Fi, then starts `follow.py` |
| `mac/auto_label.py`, `mac/train_yolo.py` | Build a dataset from recorded frames and train the detector |
| `mac/autotune.py` | Lets the robot search for faster follow settings |
| `mac/yellow_detect.py`, `mac/marker_detect.py` | Color and ArUco marker detectors for testing without a model |
| `mac/udp_receiver.py`, `mac/jpeg_check.py` | Video link and frame corruption checks |
| `mac/export_coreml.py` | Exports trained weights to Core ML |
| `mac/cam_tune.py` | Live camera tuning. Needs a `cam_tune.c` firmware module that is not in the current build |

## Setup

### 1. Flash the camera board

Built with ESP-IDF 6.1.

1. In `firmware/bin_s3/main/main.c`, set your own `AP_PASS` (8 characters or more).
2. Build and flash:

```bash
cd firmware/bin_s3
idf.py set-target esp32s3
idf.py build flash monitor
```

`sdkconfig.defaults` turns on PSRAM, 240 MHz and the Wi-Fi performance settings.

The first time you use a new motor board, set `MB_CONFIGURE` to `1` in `motor_bridge.c`, flash once to store the motor settings on the board, then set it back to `0`.

### 2. Set up the Mac

```bash
conda create -n trashbin312 python=3.12
conda activate trashbin312
pip install numpy opencv-python pillow coremltools ultralytics
```

The optional MLX detector (`DETECTOR = "mlx"`) also needs [yolo-mlx](https://github.com/thewebAI/yolo-mlx).

### 3. Run

1. Power on the bin and join the `trashbin` Wi-Fi network on the Mac.
2. Turn AWDL off (see [Troubleshooting](#troubleshooting)).
3. Start follow mode:

```bash
cd mac
./run_bin.sh        # or: python3 follow.py
```

`run_bin.sh` expects the [AWDL Control](https://github.com/james-howard/AWDLControl) app. Without it, run `follow.py` directly.

## First run

**Lift the wheels off the ground first.**

Test the motors:

```bash
python3 motor_link.py pwm FL 0.3    # spin one wheel: FL, FR, RL or RR
python3 motor_link.py speed 200     # all wheels at 200 mm/s
python3 motor_link.py gyro          # turn the robot by hand and watch the heading
python3 motor_link.py latency       # round-trip time
python3 motor_link.py drive         # keyboard driving
```

If a wheel turns the wrong way or reads the wrong speed, fix `WHEEL_AT`, `WHEEL_SIGN` and `ENC_SIGN` at the top of `motor_link.py`.

Then line up the camera with following **off**:

1. Hold an object above the front of the bin. The on-screen `fwd` value should be positive. Hold it above the left side; `left` should be positive. If not, change `FORWARD` or `LEFT` in `follow.py`.
2. Hold it 30 to 50 cm above the middle of the opening and press `c`. Copy the printed `AIM_X` and `AIM_Y` into `follow.py`.
3. Press `f` and check the arrows before putting the robot down.

| Key | Action |
|---|---|
| `f` | Start or stop following (starts off) |
| `space` | Stop now |
| `c` | Set the aim point |
| `r` | Start or stop recording training frames |
| `q` | Quit |

The camera board also stops the wheels if no command arrives for 250 ms.

## Tuning follow mode

The settings are at the top of `follow.py`.

| Setting | What it does |
|---|---|
| `OBJECT_SIZE_M` | Real width of the object in meters (e.g. `0.17` for the plate). The bin uses how big it looks to tell how high it is, so it centers the same at any height. `None` = assume a fixed height |
| `VMAX`, `AMAX` | Top speed and how fast the speed can change. Lower `AMAX` if the wheels slip or the bin tips |
| `A_BRAKE` | How hard it plans to brake. Lower it if it overshoots |
| `DELAY` | Camera + Wi-Fi + motor delay in seconds. Raise it if it overshoots, lower it if it stops short or creeps in |
| `MATCH` | How much of a moving object's speed to copy. `0` = only chase still objects |
| `STILL_GATE` | How clearly an object has to be moving before the bin treats it as moving. Higher = less overshoot on still objects |

Or let the robot tune itself. Put the object above the bin and run:

```bash
python3 autotune.py           # tries settings and prints the best ones
python3 autotune.py --apply   # also writes them into follow.py
```

## Catch mode (experimental)

```bash
python3 follow.py --catch
```

One camera can't measure distance directly. A thrown object has to follow a parabola under gravity, so `catch.py` fits the last few sightings to that curve and estimates where and when it will come down to rim height.

Measure your lens first. For example, with a 160 mm wide object held 600 mm above the camera:

```bash
python3 catch.py --focal 160 600
```

Put the result in `FOCAL_PX`, and set `CAM_TO_BIN` to the offset from the camera to the middle of the opening.

Set `LENS` to match your lens: `"fisheye"` for a wide 150 to 180° lens, `"pinhole"` for a normal one. A wide lens sees the toss earlier, which gives the bin more time to get there.

## Training the detector

1. In `follow.py`, press `r` to record frames to `dataset/raw/`. Put some frames of an empty ceiling in `dataset/raw_empty/`.
2. Label, review and train:

```bash
python3 auto_label.py label
python3 auto_label.py review
python3 train_yolo.py          # also exports to Core ML
```

When you add more frames later, run the same steps again. `label` and `review` only go through the new frames, so boxes you already fixed are left alone. Add `--all` to redo everything.

The current plate model is YOLO26-nano at 320 px, trained for 100 epochs on 888 frames. On 45 validation frames it scored 0.999 mAP50 and 0.75 mAP50-95. That is one object in a small set, so it says nothing about general trash.

An earlier experiment trained a five-class model (bottle cap, can, plastic bottle, plastic cup, plastic wrap) with yolo-mlx at 416 px for up to 30 epochs, on 2,600 training and 650 validation images.

## Network

| Port | Direction | Contents |
|---|---|---|
| UDP 5005 | Mac to robot | Optional `HELLO` to request the stream |
| UDP 5006 | Robot to Mac | JPEG frames in chunks |
| UDP 5010 | Both | Wheel commands and telemetry |

The stream starts by itself when the Mac joins the network. The robot is at `192.168.4.1`.

- **Video packet:** 18-byte header `<2sIHHII` (`TB`, frame, chunk index, chunk count, capture time in ms, frame length), then JPEG data.
- **Command:** 22 bytes: `MC`, mode, padding, sequence number, four floats. Mode 0 is wheel speed in mm/s; mode 1 is open-loop PWM from -1 to 1.
- **Telemetry:** 46 bytes: measured wheel speeds, gyro rate, heading and battery fields.

## Troubleshooting

**Frames arrive in bursts about 100 ms apart.** This was macOS AWDL (used by AirDrop and Handoff) hopping Wi-Fi channels. Turn it off with the AWDL Control app, or run `sudo ifconfig awdl0 down` (turn it back on with `up`; macOS may re-enable it by itself). With AWDL off, the stream ran at about 60 fps at 320×240 with no lost packets in testing.

**The Mac keeps dropping the `trashbin` network.** The network has no internet, which macOS treats as a fault. The firmware avoids offering itself as a router and refuses DNS lookups right away (`dns_refuse.c`), so keep both in place.

**No video.** Check that the Mac is on `trashbin`, that the serial monitor says the Mac joined, and that the macOS firewall allows Python.

**Broken or torn images.** Run `python3 jpeg_check.py` to see whether frames arrive corrupted.

**Camera init failed.** Check the pin map and that PSRAM is enabled.

## Credits

- [YOLO26](https://github.com/ultralytics/ultralytics) by Ultralytics (AGPL-3.0)
- [yolo-mlx](https://github.com/thewebAI/yolo-mlx) by webAI (AGPL-3.0)
- [esp32-camera](https://github.com/espressif/esp32-camera) by Espressif
- [AWDLControl](https://github.com/james-howard/AWDLControl) by James Howard
- Five-class experiment data: [Datasets v6](https://universe.roboflow.com/datazip/datasets-qwlnp/dataset/6), CC BY 4.0

## Author

[Shubh Patel](https://github.com/shubhbptl)
