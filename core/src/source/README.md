# Capture sources in the HAROGIC edition

- `source_harogic.cpp`: direct HTRA API loading, USB enumeration, Ethernet
  endpoint registration, UID verification and continuous IQS acquisition.
- `source_native.cpp`: lists and opens HAROGIC hardware only.
- `source.cpp`: built-in test signals, IQ file playback and source dispatch.
- The other files provide shared gain, recording, media, sample transport and
  application compatibility interfaces. They do not enable other radio hardware
  in this edition.

Other manufacturers' native drivers and API headers have been removed. The
application does not require HackRF, SoapySDR, Hamlib, RFNM, or their device SDKs.
Audio/media codecs, FFmpeg, GLFW, libusb and common DSP code are independent
application dependencies and remain in use.

See the root README for the build environment and HAROGIC USB/ETH connection flow.
