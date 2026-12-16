li x1, 2.0
li x2, 3.0
li x3, 5.0
fmadd.s x4, x1, x2, x3
outr.s x4
fmadd.s x3, x1, x2, x3
outr.s x3

li x1, -1
sltu x4, x1, x0
outr x4
slt x4, x1, x0
outr x4

li x1, 0x80000000
li x2, 1
srl x4, x1, x2
outr x4
sra x4, x1, x2
outr x4
halt
