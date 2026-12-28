# Сборка scx_apogee. Заголовки sched_ext лежат рядом, в include/: это tools/sched_ext/include ядра 7.3.11 без правок (GPL-2.0).
# Описание структур ядра берётся из работающего ядра или готовым файлом: VMLINUX_H=/usr/lib/modules/<ядро>/build/vmlinux.h.
SCX_INC ?= include
VMLINUX_H ?=
VMLINUX_BTF ?= /sys/kernel/btf/vmlinux
OUT ?= build
CLANG ?= clang
BPFTOOL ?= bpftool

BPF_CFLAGS = -g -O2 -Wall -Wno-compare-distinct-pointer-types -Wno-missing-declarations -D__TARGET_ARCH_x86 -mcpu=v3 -mlittle-endian \
	     -I$(OUT) -I$(SCX_INC)
CFLAGS ?= -O2 -g
CFLAGS += -Wall -I$(OUT) -I$(SCX_INC)

all: $(OUT)/scx_apogee

$(OUT):
	mkdir -p $@

$(OUT)/vmlinux.h: $(or $(VMLINUX_H),$(VMLINUX_BTF)) | $(OUT)
	$(if $(VMLINUX_H),cp $< $@,$(BPFTOOL) btf dump file $< format c > $@)

$(OUT)/scx_apogee.bpf.o: scx_apogee.bpf.c $(OUT)/vmlinux.h
	$(CLANG) $(BPF_CFLAGS) -target bpf -c $< -o $@

$(OUT)/scx_apogee.bpf.skel.h: $(OUT)/scx_apogee.bpf.o
	$(BPFTOOL) gen object $(OUT)/scx_apogee.linked.o $<
	$(BPFTOOL) gen skeleton $(OUT)/scx_apogee.linked.o name scx_apogee > $@

$(OUT)/scx_apogee: scx_apogee.c $(OUT)/scx_apogee.bpf.skel.h
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $< -lbpf -lelf -lz -lsystemd

clean:
	rm -rf $(OUT)

.PHONY: all clean
