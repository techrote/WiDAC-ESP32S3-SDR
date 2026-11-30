# WiDAC UAC component fork

This local component is based on Espressif `usb_device_uac` 1.3.2, from the
upstream `esp-iot-solution` revision `58c2f852125cb1606c2137fc9b697efc3ce1c3d0`
at `components/usb/usb_device_uac`. The pinned registry package hash in the
original firmware lock was
`68911d8cf5412a6620bcfe846ab97fdaecaa0718e31dbdbef87fa9e0b6fb5e26`.

The WiDAC fork adds an optional application callback for UAC playback and
capture alternate-setting activation/deactivation, plus a bus-event forwarding
API for applications that own TinyUSB's global callbacks in composite
(`CONFIG_USB_DEVICE_UAC_AS_PART`) mode. The application must receive the
callback from `uac_device_config_t`; initialization copies it into the stored
configuration. Mount, unmount, suspend, and resume update stream state and
forward transitions to the application. WiDAC uses these events to own its
audio-ring lifecycle; TinyUSB remains pinned to Espressif 0.19.0~3. The R9
physical duplex trial exposed that the callback was not copied and that the
composite application did not forward bus events. R9 therefore remains a
failed physical artifact; the corrected behavior requires a new build and
physical requalification. The upstream license and source files are retained
alongside this note.

The firmware build receipt hashes this source as part of the specimen tree.
Do not replace it with the registry component without porting the callback
contract and requalifying stream lifecycle behavior.
