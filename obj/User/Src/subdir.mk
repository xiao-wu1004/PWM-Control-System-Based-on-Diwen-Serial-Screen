################################################################################
# MRS Version: 2.3.0
# Automatically-generated file. Do not edit!
################################################################################

# Add inputs and outputs from these tool invocations to the build variables 
C_SRCS += \
../User/Src/app_task.c \
../User/Src/bsp_time.c \
../User/Src/bsp_uart0.c \
../User/Src/bsp_uart1.c \
../User/Src/drv_dwin.c \
../User/Src/drv_led.c \
../User/Src/drv_pwm.c \
../User/Src/drv_switch.c \
../User/Src/drv_touch.c \
../User/Src/main.c 

C_DEPS += \
./User/Src/app_task.d \
./User/Src/bsp_time.d \
./User/Src/bsp_uart0.d \
./User/Src/bsp_uart1.d \
./User/Src/drv_dwin.d \
./User/Src/drv_led.d \
./User/Src/drv_pwm.d \
./User/Src/drv_switch.d \
./User/Src/drv_touch.d \
./User/Src/main.d 

OBJS += \
./User/Src/app_task.o \
./User/Src/bsp_time.o \
./User/Src/bsp_uart0.o \
./User/Src/bsp_uart1.o \
./User/Src/drv_dwin.o \
./User/Src/drv_led.o \
./User/Src/drv_pwm.o \
./User/Src/drv_switch.o \
./User/Src/drv_touch.o \
./User/Src/main.o 

DIR_OBJS += \
./User/Src/*.o \

DIR_DEPS += \
./User/Src/*.d \

DIR_EXPANDS += \
./User/Src/*.234r.expand \


# Each subdirectory must supply rules for building sources it contributes
User/Src/%.o: ../User/Src/%.c
	@	riscv-none-embed-gcc -march=rv32imac -mabi=ilp32 -mcmodel=medany -msmall-data-limit=8 -mno-save-restore -fmax-errors=20 -Os -fmessage-length=0 -fsigned-char -ffunction-sections -fdata-sections -fno-common -Wunused -Wuninitialized -g -DDEBUG=1 -I"d:/MounterProjects/CH591D_Pro/StdPeriphDriver/inc" -I"d:/MounterProjects/CH591D_Pro/RVMSIS" -std=gnu99 -MMD -MP -MF"$(@:%.o=%.d)" -MT"$(@)" -c -o "$@" "$<"

