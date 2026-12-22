# ----------------------------
# Makefile Options
# ----------------------------

NAME = BTHCI
DESCRIPTION = "BT dongle terminal"
COMPRESSED = NO
ARCHIVED = NO

CFLAGS = -Wall -Wextra -Oz
CXXFLAGS = -Wall -Wextra -Oz

# ----------------------------


include $(shell cedev-config --makefile)

rtlfw:
	python3 tools/mkfw.py firmware/rtl8761bu_fw.bin firmware/rtl8761bu_config.bin
	convbin -j bin -k 8xv -i rtlfw.bin -o release/RTLFW.8xv -n RTLFW
	convbin -j bin -k 8xv -i rtlfw.bin -o release/TCFW.8xv -n TCFW
