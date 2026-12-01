                AREA    |.text.vBootStartApp|, CODE, READONLY
                THUMB
                PRESERVE8
                EXPORT  vBootStartApp

; R0 contains the App MSP. R1 contains the Thumb reset vector.
vBootStartApp   PROC
                MSR     MSP, R0
                MOVS    R0, #0
                MSR     CONTROL, R0
                ISB
                MVNS    R0, R0
                MOV     LR, R0
                CPSIE   I
                BX      R1
                ENDP
                END
