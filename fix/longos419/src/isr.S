.text
.extern interrupt_dispatch
.extern epi_note_entry
.macro Q n
.globl isr\n
isr\n:
 pushq $0
 pushq $\n
 jmp common
.endm
/* Exceptions with a CPU-pushed error code (#GP 13, #PF 14): the error
   slot is already on the stack, so only the vector is pushed. */
.macro QE n
.globl isr\n
isr\n:
 pushq $\n
 jmp common
.endm
QE 13
QE 14
Q 32
Q 33
Q 34
Q 35
Q 36
Q 37
Q 38
Q 39
Q 40
Q 41
Q 42
Q 43
Q 44
Q 45
Q 46
Q 47
Q 48
Q 49
Q 50
Q 51
Q 52
Q 53
Q 54
Q 55
Q 56
Q 57
Q 58
Q 59
Q 60
Q 61
Q 62
Q 63
Q 64
Q 65
Q 66
Q 67
Q 68
Q 69
Q 70
Q 71
Q 72
Q 73
Q 74
Q 75
Q 76
Q 77
Q 78
Q 79
Q 80
Q 81
Q 82
Q 83
Q 84
Q 85
Q 86
Q 87
Q 88
Q 89
Q 90
Q 91
Q 92
Q 93
Q 94
Q 95
Q 96
Q 97
Q 98
Q 99
Q 100
Q 101
Q 102
Q 103
Q 104
Q 105
Q 106
Q 107
Q 108
Q 109
Q 110
Q 111
Q 112
Q 113
Q 114
Q 115
Q 116
Q 117
Q 118
Q 119
Q 120
Q 121
Q 122
Q 123
Q 124
Q 125
Q 126
Q 127
Q 128
Q 129
Q 130
Q 131
Q 132
Q 133
Q 134
Q 135
Q 136
Q 137
Q 138
Q 139
Q 140
Q 141
Q 142
Q 143
Q 144
Q 145
Q 146
Q 147
Q 148
Q 149
Q 150
Q 151
Q 152
Q 153
Q 154
Q 155
Q 156
Q 157
Q 158
Q 159
Q 160
Q 161
Q 162
Q 163
Q 164
Q 165
Q 166
Q 167
Q 168
Q 169
Q 170
Q 171
Q 172
Q 173
Q 174
Q 175
Q 176
Q 177
Q 178
Q 179
Q 180
Q 181
Q 182
Q 183
Q 184
Q 185
Q 186
Q 187
Q 188
Q 189
Q 190
Q 191
Q 192
Q 193
Q 194
Q 195
Q 196
Q 197
Q 198
Q 199
Q 200
Q 201
Q 202
Q 203
Q 204
Q 205
Q 206
Q 207
Q 208
Q 209
Q 210
Q 211
Q 212
Q 213
Q 214
Q 215
Q 216
Q 217
Q 218
Q 219
Q 220
Q 221
Q 222
Q 223
Q 224
Q 225
Q 226
Q 227
Q 228
Q 229
Q 230
Q 231
Q 232
Q 233
Q 234
Q 235
Q 236
Q 237
Q 238
Q 239
Q 240
Q 241
Q 242
Q 243
Q 244
Q 245
Q 246
Q 247
Q 248
Q 249
Q 250
Q 251
Q 252
Q 253
Q 254
Q 255
common:
 pushq %rax;pushq %rbx;pushq %rcx;pushq %rdx;pushq %rbp;pushq %rsi;pushq %rdi
 pushq %r8;pushq %r9;pushq %r10;pushq %r11;pushq %r12;pushq %r13;pushq %r14;pushq %r15
 movq %rsp,%rcx
 subq $32,%rsp
 call interrupt_dispatch
.globl isr_epilogue
isr_epilogue:
 /* o152 hunt stage 10 step 1: snapshot the live rsp at epilogue entry
    (== frame base - 32) before the pops/iretq. C helper in sched.c.
    NOTE: this kernel is built --target=x86_64-pc-win32-coff, so the
    MS x64 ABI applies: the first argument goes in %rcx, NOT %rdi
    (the `common` stub likewise passes the frame in %rcx). */
 movq %rsp, %rcx
 call epi_note_entry
 addq $32,%rsp
 popq %r15;popq %r14;popq %r13;popq %r12;popq %r11;popq %r10;popq %r9;popq %r8
 popq %rdi;popq %rsi;popq %rbp;popq %rdx;popq %rcx;popq %rbx;popq %rax
 addq $16,%rsp
 iretq

/* __chkstk: MS x64 stack probe (rax = frame size; caller subtracts
   rax from rsp itself). Thread stacks are fully pre-mapped on
   Alex OS, so probing is a formality, but keep the contract. */
.globl __chkstk
__chkstk:
 pushq %rcx
 pushq %rax
 cmpq $0x1000, %rax
 leaq 24(%rsp), %rcx
 jb 1f
0:
 subq $0x1000, %rcx
 testq %rcx, (%rcx)
 subq $0x1000, %rax
 cmpq $0x1000, %rax
 ja 0b
1:
 subq %rax, %rcx
 testq %rcx, (%rcx)
 popq %rax
 popq %rcx
 ret
