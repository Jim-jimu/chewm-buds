# Prototype wiring

The ear hook carries the motion sensor, actuator and bone-conduction transducer. The breakout boards share a ground with the ESP32. This pin map matches the integrated sketch.

| ESP32 connection | Peripheral connection |
| --- | --- |
| GPIO 21 · I²C data | BNO085 SDA and DRV2605L SDA |
| GPIO 22 · I²C clock | BNO085 SCL and DRV2605L SCL |
| GPIO 25 · I²S word select | GY-PCM5102 LCK / LRCK |
| GPIO 26 · I²S bit clock | GY-PCM5102 BCK |
| GPIO 27 · I²S data out | GY-PCM5102 DIN |
| 3.3 V | BNO085, DRV2605L and converter module supply on this build |
| 5 V supply | PAM8403 power input |
| GND | Shared logic, power and signal ground |

## Motion and haptics

The working build uses a 100 kHz I²C bus and the breakout boards' existing pull-ups. The IMU has PS0 and PS1 grounded for I²C. Firmware checks 0x4A and 0x4B for the IMU and 0x5A for the haptic driver. DRV2605L OUTP and OUTN drive the 0832 linear resonant actuator. The firmware selects LRA mode and waveform library 6.

## Audio

The DAC takes the I²S clock and data signals above. Its SCK input is unused in this configuration. DAC L/G/R feed amplifier L/G/R. The transducer connects across LOUT+ and LOUT− on the left amplifier channel. The other channel stays unused. The negative speaker output is a bridge output and must stay isolated from ground.

For a bench check, keep the transducer off the wearer, turn the amplifier down before power-up, and verify the serial diagnostics first. The sketch starts a local audio sweep at boot.
