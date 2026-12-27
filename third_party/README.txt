Optional: drop miniaudio.h (https://raw.githubusercontent.com/mackron/miniaudio/master/miniaudio.h)
into this directory to enable the miniaudio backend automatically.
Without miniaudio.h, ETHDAW_R1 uses built-in zero-dependency PulseAudio/ALSA (dlopen) on Linux/WSL2
and WinMM on Windows.
