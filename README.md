"# Mini Forklift AGV

A small robot that finds a colored box with a camera, drives to it, grips it and delivers it along a route chosen by color.

[![The robot picks up the red box, delivers it and drives back](docs/images/demo.gif)](docs/AGV-demo.mp4)

*Full delivery of the red box, shown at 2x speed. [Watch the full video](docs/AGV-demo.mp4).*

## How it works

![Vehicle approaching a box](docs/images/vehicle.png)

1. **Look.** The ESP32-CAM takes a photo and finds the box by color.
2. **Aim.** It turns toward the box by at most 12°, then looks again.
3. **Approach.** It drives at most 12 cm at a time and corrects its direction after each move.
4. **Grip.** From about 27 cm, the STM32 uses the ultrasonic sensor. At 6 cm or less it checks three readings and closes the jaws.
5. **Deliver.** It returns to the start, follows the route for that color and opens the jaws.

![Control system](docs/images/system.png)

## Hardware

| Part | Connection |
| --- | --- |
| ESP32-CAM (AI Thinker) | GPIO14 to STM32 PA10, GPIO13 to STM32 PA9 |
| STM32F103C8 | Controls the motors, servo and distance sensor |
| HC-SR04 ultrasonic sensor | TRIG to PB10, ECHO to PB11, 5 V |
| Motor driver and two DC motors | PA0 and PA1 for power, PA2 to PA5 for direction |
| Gripper servo | PA8 |

All parts share a common ground.

## Folders

| Folder | Contents |
| --- | --- |
| `STM32/` | Complete STM32CubeIDE project. The robot code is in `Core/Src/main.c` |
| `backend/` | Laptop server, OpenCV detection and the ESP32-CAM sketch |
| `frontend/` | Source code of the web dashboard (React) |
| `tests/` | Simulated tests for the robot and the dashboard |
| `docs/` | Setup guide and images |

## Quick start (Windows)

1. Install [Python 3.12.10 (Windows installer, 64-bit)](https://www.python.org/downloads/release/python-31210/).
2. Run `START_ESP32.cmd`. The first run installs the Python packages. The dashboard opens at `http://127.0.0.1:8000`.
3. In STM32CubeIDE, choose **File > Import > Existing Projects into Workspace**, select the `STM32` folder, then build and flash. Do not press **Generate Code** from the `.ioc` file, because it can overwrite `main.c`.
4. In the dashboard, open **Connect camera**, enter the Wi-Fi details and download the sketch.
5. Install ArduinoJson 6.21.5 in Arduino IDE and upload the sketch to the ESP32-CAM.
6. Create a task with **Pickup only** and keep a hand near the power switch.

The full guide, with wiring checks and calibration, is in [docs/SETUP.md](docs/SETUP.md).

> **Keep the downloaded sketch private.** It contains your Wi-Fi password and pairing key. Only `backend/AGV_Camera.ino`, the empty template, belongs in this repository.

## Dashboard

![Dashboard](docs/images/dashboard.png)

## Safety

The physical power switch is the only emergency stop. Test with the wheels raised first.

## Limitations

- The wheels have no encoders, so delivery distances are timed and need calibration.
- The robot does not check whether the box is really held.
- Detection uses color and shape, so keep other objects of the same color out of view."
  
## Team

- Sally Aboud
- Razan Ahmed 
- Gamila Sherif
## Applied Control project.
