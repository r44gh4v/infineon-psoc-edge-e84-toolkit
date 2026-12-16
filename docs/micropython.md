# MicroPython sensor lab

Use this path to get a sensor reading quickly. It requires a backed-up KIT_PSE84_AI and replaces its running application. Complete the [kit and backup checks](first-hour.md#3-keep-a-way-back) first. This lab uses Infineon's tested [MicroPython v1.0.0 build for this kit](https://github.com/Infineon/micropython-psoc-edge/releases/tag/v1.0.0).

```powershell
.\.venv\Scripts\python.exe tools/e84.py micropython -k $kit
```

The launcher downloads that release into `firmware/micropython/`. Wait for programming to verify. Open a serial terminal that can send keystrokes, such as Tera Term, PuTTY or Thonny configured for generic MicroPython. Select the kit's COM port at **115200 8N1**. Close other serial clients first. Press Enter, or Ctrl+C if a script is running, to reach `>>>`. The e84 `monitor` command only displays UART output.

At the MicroPython prompt, enter the following one line at a time:

```python
from machine import I2C
import time
bus = I2C(scl="P8_0", sda="P8_1", freq=400000)
print([hex(addr) for addr in bus.scan()])
bus.writeto(0x44, b"\xfd")
time.sleep_ms(10)
sample = bus.readfrom(0x44, 6)
temperature = -45 + 175 * ((sample[0] << 8) | sample[1]) / 65535
print(temperature)
```

Expect an address list including `0x44` and a temperature in degrees Celsius. The exact value depends on the environment and board heating. This short exercise illustrates the bus and conversion. A deployed sensor driver should check the sensor CRC and handle retries. Repeat the measurement and consider how you would log it once per second.

If the REPL is silent, check that the correct firmware was programmed and that you can send keystrokes. If the sensor is absent, confirm the kit model and pin names before trying a different bus. Return the board to the agreed image using [the recovery guide](debug-and-recover.md).
