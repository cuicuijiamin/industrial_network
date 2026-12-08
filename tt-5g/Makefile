INET_ROOT ?= ../inet
SIMU5G_ROOT ?= ../simu5G
INET_SRC := $(abspath $(INET_ROOT))/src
SIMU5G_SRC := $(abspath $(SIMU5G_ROOT))/src

.PHONY: all clean cleanall makefiles checkmakefiles

all: checkmakefiles
	$(MAKE) -C src

clean: checkmakefiles
	cd src && $(MAKE) clean

cleanall: checkmakefiles
	cd src && $(MAKE) MODE=release clean
	cd src && $(MAKE) MODE=debug clean
	rm -f src/Makefile

makefiles:
	cd src && opp_makemake -f --deep --make-so -o tt_5g -O out -I. \
		-DINET_IMPORT -I"$(INET_SRC)" -I"$(SIMU5G_SRC)" \
		-L"$(SIMU5G_SRC)" -L"$(INET_SRC)" -lsimu5g'$$(D)' -lINET'$$(D)'

checkmakefiles:
	@if [ ! -f src/Makefile ]; then \
	echo; \
	echo '======================================================================='; \
	echo 'src/Makefile does not exist. Please use "make makefiles" to generate it!'; \
	echo '======================================================================='; \
	echo; \
	exit 1; \
	fi
