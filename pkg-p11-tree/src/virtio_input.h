#ifndef LONGOS_VIRTIO_INPUT_H
#define LONGOS_VIRTIO_INPUT_H
/* o138: virtio-input driver (device 0x1052, modern transport only —
   QEMU 8.2 offers no transitional input device). Second consumer of
   the generic modern layer built in o137. Events feed the shared
   input layer: keys via input_dev_push_key, pointer via
   mouse_usb_event / mouse_usb_absolute / mouse_usb_wheel. */
void virtio_input_init(void);
/* Drain completed event-queue entries for every device. Called from
   input_dev.c drain(), i.e. in the same context as the USB HID drain. */
void virtio_input_poll(void);
#endif
