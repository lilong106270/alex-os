#ifndef MOUSE_H
#define MOUSE_H
/* PS/2 mouse on the i8042 aux port (IRQ12): packet assembly in the IRQ
   handler, cursor rendering deferred to mouse_poll (thread context).
   Button state is tracked in the IRQ handler; press/release edges are
   queued for the window manager to consume in thread context. */
void mouse_init(void);
void mouse_irq(void);
void mouse_usb_event(int dx, int dy, u8 buttons);
void mouse_usb_absolute(int x, int y, u8 buttons);
void mouse_poll(void);
int mouse_x(void);
int mouse_y(void);
u8 mouse_buttons(void);          /* bit0 left, bit1 right, bit2 middle */
bool mouse_take_press(u8 mask);  /* consume one press edge */
bool mouse_take_release(u8 mask);
int mouse_take_wheel(void);      /* consume accumulated wheel delta (+ = up) */
void mouse_usb_wheel(int d);     /* o138: virtio-input wheel feeds acc_wheel */
bool mouse_wheel_mode(void);     /* true if the IntelliMouse knock succeeded */
void mouse_set_speed(int mode);  /* O26: 0 slow (1/2), 1 normal, 2 fast (2x) */
int mouse_get_speed(void);
#endif
