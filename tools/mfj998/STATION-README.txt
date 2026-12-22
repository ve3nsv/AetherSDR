MFJ-998 STATION PROGRAM  -  test version

Runs on the computer the MFJ-998 is plugged into, so that AetherSDR can use the
tuner from another computer. Use it with the AetherSDR made from the same build.

FIRST START
  1. Close anything else using the tuner's COM port. That includes AetherSDR
     on this computer: disconnect its MFJ-998 first.
  2. Unzip into a folder of your own, not Program Files.
  3. Run mfj998-station.exe.
  4. Choose the tuner's COM port and the address to use. Tailscale is the
     choice for use away from home.
  5. If Windows Firewall asks, allow it on private networks.
     Tailscale may count as a public network: if AetherSDR cannot connect,
     allow the program there too.
  6. It shows an address, a port and an access code. Leave the window open.

IN AETHERSDR
  Radio Setup, Peripherals, MFJ-998 IntelliTuner:
    Connection Type   Network
    Address and port  as the station program shows
    Access code       as shown, with the dashes
  Press Connect. AetherSDR must also be connected to the radio: the tuner is
  sent nothing until the station knows whether the radio is transmitting.
  "Allow TUNE" and "Allow control writes" are off until you tick them.

AetherSDR on the station computer connects the same way, with the same address.
The first AetherSDR to connect operates the tuner; any others only watch.

SAFETY
  - Never forward this program's port on a router. The access code is never
    sent, but the tuner's readings and commands are not encrypted. Tailscale
    encrypts them.
  - Keep a way to stop transmitting that does not depend on this link.

FILES (beside the program)
  mfj998-station.json   the settings, including the access code. Delete it to
                        set up again, or run: mfj998-station.exe --setup
  mfj998-station.log    what happened and when. Send this with a problem report
                        (it shows network addresses, but not the access code).
