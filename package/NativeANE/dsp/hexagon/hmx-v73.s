.text
.globl hmx_dot
.type hmx_dot,@function
.p2align 4
hmx_dot:
  bias = mxmem2(r4)
  mxclracc.hf
  { activation.hf = mxmem(r0,r3):deep
    weight.hf = mxmem(r1,r3) }
  r5 = #0
  mxmem(r2,r5):after.hf = acc
  jumpr r31
.size hmx_dot, .-hmx_dot
