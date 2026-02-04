################################################################################
# MRS Version: 2.3.0
# Automatically-generated file. Do not edit!
################################################################################
-include ../makefile.init

RM := rm -rf

# All of the sources participating in the build are defined here
-include sources.mk
-include User/Src/subdir.mk
-include StdPeriphDriver/subdir.mk
-include Startup/subdir.mk
-include RVMSIS/subdir.mk
-include subdir.mk
-include objects.mk

ifneq ($(MAKECMDGOALS),clean)
ifneq ($(strip $(S_DEPS)),)
-include $(S_DEPS)
endif
ifneq ($(strip $(S_UPPER_DEPS)),)
-include $(S_UPPER_DEPS)
endif
ifneq ($(strip $(ASM_DEPS)),)
-include $(ASM_DEPS)
endif
ifneq ($(strip $(ASM_UPPER_DEPS)),)
-include $(ASM_UPPER_DEPS)
endif
ifneq ($(strip $(C_DEPS)),)
-include $(C_DEPS)
endif
endif

-include ../makefile.defs

# Add inputs and outputs from these tool invocations to the build variables 
SECONDARY_FLASH += \
CH591D_Pro.hex \

SECONDARY_LIST += \
CH591D_Pro.lst \

SECONDARY_SIZE += \
CH591D_Pro.siz \


# All Target
all: 
	$(MAKE) --no-print-directory main-build 

main-build: CH591D_Pro.elf secondary-outputs

# Tool invocations
CH591D_Pro.elf: $(OBJS) $(USER_OBJS_ESCAPE)
	@	riscv-none-embed-gcc -march=rv32imac -mabi=ilp32 -mcmodel=medany -msmall-data-limit=8 -mno-save-restore -fmax-errors=20 -Os -fmessage-length=0 -fsigned-char -ffunction-sections -fdata-sections -fno-common -Wunused -Wuninitialized -g -T "d:/MounterProjects/CH591D_Pro/Ld/Link.ld" -nostartfiles -Xlinker --gc-sections -L"d:\MounterProjects\CH591D_Pro" -L"d:/MounterProjects/CH591D_Pro/StdPeriphDriver" -Xlinker --print-memory-usage -Wl,-Map,"CH591D_Pro.map" --specs=nano.specs --specs=nosys.specs -o "CH591D_Pro.elf" $(OBJS) $(LIBS)
CH591D_Pro.hex: CH591D_Pro.elf
	@	riscv-none-embed-objcopy -O ihex "CH591D_Pro.elf" "CH591D_Pro.hex"
CH591D_Pro.lst: CH591D_Pro.elf
	@	riscv-none-embed-objdump --source --all-headers --demangle --line-numbers --wide "CH591D_Pro.elf" > "CH591D_Pro.lst"
CH591D_Pro.siz: CH591D_Pro.elf
	riscv-none-embed-size --format=berkeley "CH591D_Pro.elf"

# Other Targets
clean:
	-$(RM) $(DIR_OBJS) $(SECONDARY_FLASH)$(SECONDARY_LIST)$(SECONDARY_SIZE) CH591D_Pro.elf
	-$(RM) $(DIR_EXPANDS) $(CALLGRAPH_DOT)
	-$(RM) $(DIR_DEPS)
secondary-outputs: $(SECONDARY_FLASH) $(SECONDARY_LIST) $(SECONDARY_SIZE)

.PHONY: all clean dependents

-include ../makefile.targets