
#
# This file sets up the environment so you can add some variables to your link line
# and it will use all the appropriate libaries that you've copied into the same directory.
# 
# Then on your link line, use VALVE_LINUX_LIB_BEGIN_XXX before your obj files and
# VALVE_LINUX_LIB_END_XXX after your obj files (where XXX=SO or EXE).
#



# Linker flags specifically for executables or so's.
# If this is 0, then we use the libs in src/lib/linux/system instead of gathering them from
# whatever machine the code is built on. This ensures the libc version stays the same.
USE_LOCAL_MACHINE_LIBRARIES=1



#
# Automatically deduce the directory that this file is in since we
# assume that the system libraries are in the same directory.
#
tmplastword = $(word $(words $(MAKEFILE_LIST)), $(MAKEFILE_LIST))
VALVE_LINUX_LIB_DIR := $(dir $(tmplastword))




ifeq ($(TARGET_PLATFORM),cygwin)
	VALVE_LINUX_LIB_START_EXE=-lm -ldl -lpthread
	VALVE_LINUX_LIB_END_EXE=-lstdc++ -lgcc

	VALVE_LINUX_LIB_START_SO=
	VALVE_LINUX_LIB_END_SO=-lstdc++ -lgcc
else
	ifeq ($(USE_LOCAL_MACHINE_LIBRARIES),1)
		VALVE_LINUX_LIB_START_EXE=-lm -ldl -lpthread
		VALVE_LINUX_LIB_END_EXE=-lstdc++ -lgcc_eh

		VALVE_LINUX_LIB_START_SO=
		VALVE_LINUX_LIB_END_SO=-lstdc++ -lgcc_eh
	else
		#
		# All the standard libraries. These were copied off the Linuxhl2 machine and they
		# were discovered by running the standard link line with -v to see what was being passed in.
		#
		# Note that it was including libc.so, but that was just a linker script that specified some 
		# absolute paths to /lib/libc.so.6, so we had to copy those files specifically info the lib directory.
		#
		# Note that the dynamic linker /lib/ld-linux.so.2 (which the normal ld or collect2 command line specifies
		# with -dynamic-linker) is allowed to come from an absolute path because -dynamic-linker remembers
		# the exact path you specify (so it'd look for ./lib/ld-linux.so.2 and we'd have to ship that binary
		# but each Linux system needs its own magic version of that binary).
		#
		VALVE_LINUX_LIB_START_EXE=-nostdlib \
			$(VALVE_LINUX_LIB_DIR)/crt1.o \
			$(VALVE_LINUX_LIB_DIR)crti.o \
			$(VALVE_LINUX_LIB_DIR)crtbegin.o \
			$(VALVE_LINUX_LIB_DIR)libm.so \
			$(VALVE_LINUX_LIB_DIR)libdl.so \
			$(VALVE_LINUX_LIB_DIR)libpthread.so

		VALVE_LINUX_LIB_END_EXE=$(VALVE_LINUX_LIB_DIR)libstdc++.a \
			$(VALVE_LINUX_LIB_DIR)libgcc_eh.a \
			$(VALVE_LINUX_LIB_DIR)libgcc.a \
			$(VALVE_LINUX_LIB_DIR)libgcc_eh.a \
			\
			$(VALVE_LINUX_LIB_DIR)libc.so.6 \
			$(VALVE_LINUX_LIB_DIR)libc_nonshared.a \
			\
			$(VALVE_LINUX_LIB_DIR)libgcc.a \
			$(VALVE_LINUX_LIB_DIR)libgcc_eh.a \
			\
			$(VALVE_LINUX_LIB_DIR)crtend.o \
			$(VALVE_LINUX_LIB_DIR)crtn.o \
			$(VALVE_LINUX_LIB_DIR)ld-linux.so.2


		# These come before the app's object files.
		VALVE_LINUX_LIB_START_SO=-nostdlib \
			$(VALVE_LINUX_LIB_DIR)crti.o \
			$(VALVE_LINUX_LIB_DIR)crtbeginS.o \
			$(VALVE_LINUX_LIB_DIR)libm.so \
			$(VALVE_LINUX_LIB_DIR)libdl.so \
			$(VALVE_LINUX_LIB_DIR)libpthread.so \
			$(VALVE_LINUX_LIB_DIR)libgcc_eh.a
		
		# These come after the app's object files.
		VALVE_LINUX_LIB_END_SO=$(VALVE_LINUX_LIB_DIR)libstdc++.a \
			$(VALVE_LINUX_LIB_DIR)libgcc_eh.a \
			$(VALVE_LINUX_LIB_DIR)libgcc.a \
			\
			$(VALVE_LINUX_LIB_DIR)libc.so.6 \
			$(VALVE_LINUX_LIB_DIR)libc_nonshared.a \
			\
			$(VALVE_LINUX_LIB_DIR)libgcc.a \
			$(VALVE_LINUX_LIB_DIR)crtendS.o \
			$(VALVE_LINUX_LIB_DIR)crtn.o
	endif
endif

