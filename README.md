# Electronic Password Lock

An embedded electronic password lock based on the 8051 microcontroller, developed in C and simulated using Proteus.

## Features

- Four-digit PIN authentication
- 4×4 matrix keypad input
- LCD1602 real-time display
- Password modification and reset
- 10-second lockout after three failed attempts
- Buzzer alarm
- Input correction and automatic countdown

## Development Environment

| Component | Specification |
|-----------|---------------|
| Microcontroller | AT89C51 |
| Language | Embedded C |
| IDE | Keil µVision |
| Simulator | Proteus |
| Clock Frequency | 12 MHz |
| Display | LCD1602 |

## Circuit Diagram

![Circuit Diagram](circuit.png)

## Simulation Results

### Password Modification

![Password Modification](pin-change.png)

### Automatic Lockout

![Automatic Lockout](lockout.png)

## Getting Started

1. Compile lock.c using Keil C51.
2. Recreate the circuit in Proteus using the diagram.
3. Load elock.hex into the microcontroller.
4. Set the clock frequency to 12 MHz.
5. Start the simulation.

The default simulation PIN is 1234.

## Project Files

- [Source Code](lock.c)
- [Compiled Firmware](elock.hex)
- [Circuit Diagram](circuit.png)

## License

This project is licensed under the MIT License.
