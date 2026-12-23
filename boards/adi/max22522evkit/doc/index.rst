.. zephyr:board:: max22522evkit

Overview
********

The MAX22522EVKIT is the evaluation board for the MAX22522, an IO-Link device
transceiver with an integrated Arm Cortex-M0.

(Image courtesy of Analog Devices, Inc., taken from the `MAX22522EVKIT web page`_.)

Hardware
********

- MAX22522

  - Arm Cortex-M0, up to 36.864 MHz
  - 64 kB RAM for code and data, 4 kB data RAM
  - 12 GPIOs, I2C host, SPI host, timer with PWM output, watchdog
  - ADC, DAC, comparator, temperature sensor
  - IO-Link transceiver

- 128 kB SPI EEPROM and 16 kB I2C EEPROM
- RGB LED
- SWD connector (10 pins, 1.27 mm pitch)
- Connector for an I2C display

Supported Features
==================

.. zephyr:board-supported-hw::

System Clock
============

The core runs at 36.864 MHz, from the precision oscillator with the PLL.

Memory
======

The MAX22522 has no flash. Its boot ROM copies the application from an external EEPROM to RAM.
The first 48 kB of the RAM are for code and the other 16 kB for data. To move the boundary, replace
the devicetree nodes ``code_ram`` and ``sram0`` in an overlay.

Console
=======

The MAX22522 has no UART. The console uses SEGGER RTT.

Programming and Debugging
*************************

.. zephyr:board-supported-runners::

Connect a debug probe to J1 and set SW1 to SWD.

Flashing
========

``west flash`` loads the application to RAM. It is lost on a power cycle, after which the board boots
the firmware in its EEPROM again.

.. zephyr-app-commands::
   :zephyr-app: samples/hello_world
   :board: max22522evkit
   :goals: build flash

Show the output with ``west rtt``.

The default runner is ``jlink``. The ``openocd`` runner also uses a J-Link by default. To use another
debug probe, set the environment variable ``OPENOCD_INTERFACE`` to its OpenOCD interface
configuration, for example ``cmsis-dap`` or ``stlink-dap``.

There is no runner for the EEPROM. The `MAX22522EVKIT user guide`_ describes how to program it.

Debugging
=========

.. zephyr-app-commands::
   :zephyr-app: samples/hello_world
   :board: max22522evkit
   :goals: debug

.. note::

   With ``pyocd``, enter ``monitor reset halt`` and ``load`` in GDB before you start the application.
   With ``probe-rs``, run ``west flash`` first, because ``west debug`` does not load the application.

References
**********

- `MAX22522EVKIT web page`_
- `MAX22522EVKIT user guide`_
- `MAX22522 web page`_
- `MAX22522 data sheet`_
- `MAX22522 reference manual`_

.. _MAX22522EVKIT web page:
   https://www.analog.com/en/resources/evaluation-hardware-and-software/evaluation-boards-kits/max22522evkit.html

.. _MAX22522EVKIT user guide:
   https://www.analog.com/media/en/technical-documentation/user-guides/max22522evkit.pdf

.. _MAX22522 web page:
   https://www.analog.com/en/products/max22522.html

.. _MAX22522 data sheet:
   https://www.analog.com/media/en/technical-documentation/data-sheets/max22512_max22522.pdf

.. _MAX22522 reference manual:
   https://www.analog.com/media/en/technical-documentation/user-guides/max22512_max22522_reference-manual.pdf
