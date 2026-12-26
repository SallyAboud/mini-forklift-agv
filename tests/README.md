# Software checks

Run these checks from the AGV-Project root. They use mock values and do not drive the vehicle.

## ESP32 logic

Use Python 3, a C++11 compiler and the bundled ArduinoJson headers. On Linux, run

```sh
unzip -q extras/ArduinoJson-6.21.5.zip -d test-libs
python tests/testcamera.py
g++ -std=c++11 -Itest-libs/ArduinoJson/src tests/testcamera.cpp -o testcamera
./testcamera
```

The Python generator extracts the task and route logic from the actual Arduino template and substitutes mock network and serial functions. It writes tests/testcamera.cpp from esp32_mock.hpp and the two JSON lines in deliver.jsonl. The resulting executable checks scripted tasks, idle readings and a simulated box that reacts to every turn and step.

## STM32 logic

Use the STM32F1 HAL and CMSIS header directories from your CubeIDE project. The example assumes the standard Drivers folder and a HAL configuration header in Core/Inc. Set CUBE to that project directory.

```sh
gcc -I"$CUBE/Core/Inc" -I"$CUBE/Drivers/STM32F1xx_HAL_Driver/Inc" -I"$CUBE/Drivers/CMSIS/Include" -I"$CUBE/Drivers/CMSIS/Device/ST/STM32F1xx/Include" -DSTM32F103xB -DUSE_HAL_DRIVER -ffunction-sections -fdata-sections -Wl,--gc-sections tests/stmtest.c -o stmtest
./stmtest
```

This host test includes the supplied main.c and mocks hardware registers, time, echoes and the serial link. It drives a simple physical model of the robot and box through more than 1,500 pickups with weak wheels, missed echoes, an echo lost near the box, wiring faults and link loss. Mocked electronics cannot verify physical drift, braking distance or grip.

## Camera detection

Run `python tests/vision.py` with the backend dependencies installed. The test uses synthetic JPEGs to check large and small red targets, ambiguous pairs, and rejection of small clutter.

## Dashboard

In a Python 3.12 environment install the backend requirements, Pillow and Playwright. Use Linux with Bash and a local Chromium installation. Run `python -m playwright install chromium` or set CHROMIUM_PATH to your Chromium executable. Run `bash tests/test_dashboard.sh`. The script copies the application into a temporary directory, starts a local test server on 127.0.0.1 port 37812 and checks the website using a mock device and a generated red rectangle. Test key and image files stay in the temporary directory.
