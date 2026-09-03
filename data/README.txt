# Kelsey Forest Observatory Data

This directory contains raw environmental monitoring data collected by the
Kelsey Forest Observatory (KFO).

## Stations

- KFO_MEADOW — open meadow
- KFO_DECID — deciduous forest
- KFO_CONIF — mixed conifer/hemlock forest

## Data collection

Production monitoring began on August 21, 2026.

Stations record observations every 10 minutes using firmware version 1.2.0.

Each station includes:

- METER ATMOS-14 air temperature/RH/barometric pressure sensor
- Apogee PAR sensor
- METER TEROS-12 at 15 cm
- METER TEROS-21 at 15 cm
- METER TEROS-12 at 30 cm
- METER TEROS-21 at 30 cm

## Raw data

CSV files in the station directories are preserved as downloaded from the
station SD cards. Raw values should not be modified.

## KFO_CONIF RTC issue

The KFO_CONIF real-time clock reset immediately before the August 21, 2026
deployment.

Timestamp correction anchor:

Recorded: 2000-01-01 01:30:00
Actual:   2026-08-21 15:50:00 EDT

The logger continued recording at the correct 10-minute interval, so timestamps
from this period can be corrected by applying a constant offset.