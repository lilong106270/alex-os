# O28 HDA design notes (written while O27 regression runs; build after)

Device: -device ich9-intel-hda -device hda-output,audiodev=wav
PCI: class 0x04 subclass 0x03 (8086:293E on q35). BAR0 MMIO.
Verbs: Immediate Command interface only (ICOI 0x64 / ICII 0x60 / ICIS 0x68:
write verb, set ICB, poll ICB clear + IRV set, read ICII). No CORB/RIRB.
Registers: GCTL 0x08 (CRST bit0), STATESTS 0x0E, ICIS 0x68, ICII 0x60, ICOI 0x64.
Stream 0 regs (base 0x80, stride 0x20): CTL 0x80 (SRST b0, RUN b1),
STS 0x83 (BCIS b2), LPIB 0x84, CBL 0x88, LVI 0x8C, FORMAT 0x92,
BDPL 0x98, BDPU 0x9C.
Codec walk (cad 0): root NID0 subordinate count (F04/04) -> AFG (type 1)
-> its widgets: type from F00/09 bits 23:20 (0=DAC out, 4=pin complex).
Pin: F00/0C pin caps (bit4 output capable); connection list F01/F02 len+
entries; set conn select 0x701 to DAC; EAPD 0x70C bit1 if pin cap bit16.
Power D0 = 0x705 payload 0 on AFG/DAC/pin. Pin ctl 0x707 = 0x40 (OUT_EN).
DAC: fmt 0x200 = 0x0011 (48k PCM 16bit 2ch); stream/chan 0x706 = 0x10.
Amp: 0x300 payload: set-out b15 | right b13 | left b12 | gain b6:0 |
mute b7. vol% -> gain = pct*127/100; pct==0 -> mute bit.
PCM: static buffer 192000B (1s @48k stereo s16), BDL 2 entries x 96000B,
IOC both, LVI=1, CBL=192000. Play: SRST cycle -> BDPL/PU -> LVI/CBL ->
fmt -> RUN; poll LPIB advance + sched_ticks deadline; stop RUN.
Shell: "beep" cmd; settings page Sound (idx 3!) with volume cycle row,
test button; cfg key vol= persisted; boot applies after hda_init.
Sidebar becomes 12 pages: 0外观 1显示 2网络 3声音 4通知 5存储 6应用
7输入 8安全 9用户 10时间 11关于. MUST update tests: o21 (about click
(528,526)->(528,555), page 10->11 log), o23/o24 (security idx 7->8:
sidebar (528,439)->(528,468)), o26 (nav indices 3..10 shift +1 after 声音:
notif 3->4, storage 4->5, apps 5->6, input 6->7, security 7->8,
user 8->9, time 9->10, about 10->11).
Test: custom QEMU args (hda devices + wav audiodev to TMP/out.wav);
guest: gui settings -> sound page -> test beep at 100 -> beep via shell
at volume 25 -> host analyzes WAV RMS ratio > 2x + tone freq ~880.
