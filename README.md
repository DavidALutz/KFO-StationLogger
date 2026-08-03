# KFO Station Logger

Firmware and documentation for the Kelsey Forest Observatory (KFO)
at Colby-Sawyer College.

## Hardware

- EnviroDIY Mayfly v0.5b
- DS3231 RTC
- microSD logging
- 12 V motorcycle battery
- SDI-12 sensor network

## Sensors

- ATMOS-14
- Apogee SQ-421X PAR
- TEROS-12 (15 cm)
- TEROS-21 (15 cm)
- TEROS-12 (30 cm)
- TEROS-21 (30 cm)

## Logging

- Logging interval: 2 minutes
- Sleep mode between measurements
- CSV output to SD card
- Startup diagnostics written to `startup.txt`

## Repository Structure

firmware/ — Arduino sketches

libraries/ — Modified Arduino-SDI-12 library

documentation/ — Wiring, deployment notes, software environment

hardware/ — Parts lists and hardware documentation

## Author

David Lutz

Environmental Science & Studies

Colby-Sawyer College