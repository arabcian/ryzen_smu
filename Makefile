MOD 				:= ryzen_smu
VERSION				:= 0.3.0
TARGET				:= $(shell uname -r)
DKMS_ROOT_PATH			:= /usr/src/$(MOD)-$(VERSION)
DKMS_STAGE_DIR			?= $(DKMS_ROOT_PATH)

KERNEL_MODULES			:= /lib/modules/$(TARGET)

ifneq ("","$(wildcard /usr/src/linux-headers-$(TARGET)/*)")
	KERNEL_BUILD		:= /usr/src/linux-headers-$(TARGET)
else
ifneq ("","$(wildcard /usr/src/kernels/$(TARGET)/*)")
	KERNEL_BUILD		:= /usr/src/kernels/$(TARGET)
else
	KERNEL_BUILD		:= $(KERNEL_MODULES)/build
endif
endif

# A clang-built kernel records clang-only flags (-mstack-alignment,
# -mretpoline-external-thunk, ...) that gcc rejects, so match its toolchain
# unless LLVM= is given explicitly.
ifeq ($(origin LLVM), undefined)
ifneq ($(shell grep -qs '^CONFIG_CC_IS_CLANG=y' $(KERNEL_BUILD)/.config && echo y),)
LLVM				:= 1
endif
endif
KMAKE				:= $(MAKE) -C $(KERNEL_BUILD) M=$(CURDIR) $(if $(LLVM),LLVM=$(LLVM))

obj-m				:= $(MOD).o
$(MOD)-objs		 	:= drv.o smu.o

.PHONY: all modules clean dkms-stage dkms-install dkms-uninstall insmod checkmod

all: modules

debug:
	@$(KMAKE) ccflags-y+=-DDEBUG modules

modules:
	@$(KMAKE) modules

clean:
	@$(KMAKE) clean
	rm -rf *.o

dkms-stage:
	mkdir -p "$(DKMS_STAGE_DIR)"
	cp -f "$(CURDIR)/Makefile" "$(CURDIR)/LICENSE" "$(CURDIR)"/*.c "$(CURDIR)"/*.h "$(DKMS_STAGE_DIR)/"
	sed -e "s/@CFLGS@/${MCFLAGS}/" -e "s/@VERSION@/$(VERSION)/" \
		"$(CURDIR)/dkms.conf" > "$(DKMS_STAGE_DIR)/dkms.conf"
	printf '%s\n' "$(VERSION)" > "$(DKMS_STAGE_DIR)/VERSION"

dkms-install:
	@set -e; \
	status="$$(dkms status -m "$(MOD)" -v "$(VERSION)")"; \
	if [ -z "$$status" ]; then \
		$(MAKE) --no-print-directory dkms-stage DKMS_STAGE_DIR="$(DKMS_ROOT_PATH)" VERSION="$(VERSION)"; \
		dkms add -m "$(MOD)" -v "$(VERSION)"; \
	else \
		for f in Makefile LICENSE *.c *.h; do \
			cmp -s "$(CURDIR)/$$f" "$(DKMS_ROOT_PATH)/$$f" || { \
				echo "$(MOD)/$(VERSION) is already registered from different sources: DKMS would keep the old build." >&2; \
				echo "Run 'make dkms-uninstall' first, or change VERSION." >&2; \
				exit 1; }; \
		done; \
	fi; \
	status="$$(dkms status -m "$(MOD)" -v "$(VERSION)" -k "$(TARGET)")"; \
	case "$$status" in \
		*": installed"*) exit 0 ;; \
		*": built"*) ;; \
		*) dkms build -m "$(MOD)" -v "$(VERSION)" -k "$(TARGET)" ;; \
	esac; \
	dkms install -m "$(MOD)" -v "$(VERSION)" -k "$(TARGET)"

dkms-uninstall:
	dkms remove ryzen_smu/$(VERSION) --all
	rm -rf $(DKMS_ROOT_PATH)

insmod:
	sudo rmmod $(MOD).ko; true
	sudo insmod $(MOD).ko

checkmod:
	lsmod | grep $(MOD)
	cat /proc/modules | grep $(MOD)
	cat /sys/kernel/$(MOD)_drv/drv_version
	@echo "running srcversion:   $$(cat /sys/module/$(MOD)/srcversion)"
	@echo "installed srcversion: $$(modinfo -F srcversion $(MOD))"
	modinfo $(MOD)
