from pathlib import Path
import subprocess,shutil
R=Path(__file__).resolve().parents[1];S=R/'src';O=R/'build';O.mkdir(exist_ok=True)
C=shutil.which('clang');L=shutil.which('lld-link')
files=[
'lib.c','serial.c','ramfs.c','gpt.c','fat32.c','wal.c','fs.c','vfs.c','shell.c','usb_diag.c','memory.c','acpi.c','apic.c','ioapic.c','interrupt.c','idt.c','keyboard.c','console.c',
'pci.c','pci_mmio.c','msi.c','apic_timer.c','hw_irq.c','device.c','device_pci.c','block.c',
'xhci.c','xhci_usb.c','usb_hid.c','nvme.c',
'usb_input.c','hid_boot36.c','usb36_diag.c','xhci_dma.c','xhci_trb.c','xhci_transfer.c','xhci_context.c','xhci_hw.c','xhci_event.c',
'xhci_cmd.c','xhci_dispatch.c','xhci_completion.c','xhci_event_dispatch.c','xhci_event32.c','xhci_ep0_32.c','usb_hid_hw.c',
'usb_desc.c','usb_control.c','input_dev.c','xhci_hid3.c','xhci_control.c','usb_enum.c','kernel.c','efi_main.c'
]
objs=[]
for f in files:
 o=O/(f[:-2]+'.obj')
 subprocess.check_call([C,'--target=x86_64-pc-win32-coff','-ffreestanding','-fno-stack-protector','-fno-builtin','-mno-red-zone','-I'+str(S),'-c',str(S/f),'-o',str(o)])
 objs.append(o)
o=O/'isr.obj'
subprocess.check_call([C,'--target=x86_64-pc-win32-coff','-ffreestanding','-fno-builtin','-mno-red-zone','-I'+str(S),'-c',str(S/'isr.S'),'-o',str(o)])
objs.append(o)
subprocess.check_call([L,'/subsystem:efi_application','/entry:efi_main','/nodefaultlib','/machine:x64','/out:'+str(O/'BOOTX64.EFI')]+[str(x) for x in objs])
print('BUILD SUCCESS',O/'BOOTX64.EFI')
