# SpaceNavigator

A 3Dconnexion 6-DoF mouse pans and zooms.
On Linux and macOS it goes through
[spacenavd](http://spacenav.sourceforge.net) — no libspnav or X11
needed; FVoyager connects to spacenavd's socket (`/var/run/spnav.sock`,
or `FV_SPNAV_SOCKET`) and reconnects if the daemon restarts. On Windows
it reads the device directly (raw input), so 3Dconnexion's driver is not
needed; *Read the device directly* in the panel turns that off. If
3DxWare is also running, both would act on the cap: the panel says so,
and the fix is in 3DxWare's own settings — with FVoyager in front, open
the 3Dconnexion settings (it shows FVoyager's per-application profile)
and turn off pan/zoom and rotation there, or untick *Read the device
directly* to leave the device to 3DxWare. (FVoyager does not write
3DxWare's profile files: the driver owns them and sets aside ones it did
not make.) The Windows path has been tried with a real device. Push the cap sideways or forward/back to pan (the
deflection sets the speed), lift it / press it down to zoom out / in (or
twist it, if chosen); the left button fits the image, the right one zooms
to 1:1. It drives the image under the pointer (the main view, or e.g. an
FFT panel image) and only while FVoyager is the active application.
Tools ▸ SpaceNavigator sets speeds, dead zone, tilt-to-pan, inversions
and button actions (saved between runs) and shows the live axes. Python:
`call_plugin("spacenav", "get")` / `("spacenav", "set", pan_speed=2, …)`.
