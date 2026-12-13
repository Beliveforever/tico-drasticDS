#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libnx/switch_rules

#---------------------------------------------------------------------------------
TARGET		:=	$(notdir $(CURDIR))
APP_TITLE	:=	Drastic DS
APP_AUTHOR	:=	naga
APP_VERSION	:=	1.2.2
BUILD		:=	build
SOURCES		:=	source source/hooks source/switch
DATA		:=	data
INCLUDES	:=	source source/switch
DFX_GENERATED ?=
ifneq ($(strip $(DFX_GENERATED)),)
DATA		+=	$(DFX_GENERATED)/data
INCLUDES	+=	$(DFX_GENERATED)/include
endif
STORAGE_BUILD ?= $(TOPDIR)/launcher/dependencies/build
LIBSMB2_INCLUDE ?= $(STORAGE_BUILD)/_deps/libsmb2-src/include
LIBUSBHSFS_INCLUDE ?= $(STORAGE_BUILD)/_deps/libusbhsfs-src/include
MESA_SDK ?= $(TOPDIR)/../mesa-switch-unified-sdk
DEKO_DEPS ?= $(TOPDIR)/.drasticds-nx-cache/deko-deps
DEKO_LIBS := $(DEKO_DEPS)/lsfg/liblsfg.a \
			 $(DEKO_DEPS)/lsfg/liblsfg_spirv_cross.a \
			 $(DEKO_DEPS)/uam-generated/uam_isolated.o
INCLUDES += third_party/lsfg-deko3d/include $(DEKO_DEPS)/lsfg/include

#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
ARCH	:=	-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
OPTIMIZATION := -O3 -flto=auto

DEFINES	:=	-D__SWITCH__

ifeq ($(WOPLAY_MODULE),1)
TARGET := woplay-drastic
APP_TITLE := WoPlay DraStic
APP_AUTHOR := WoPlay
APP_VERSION := $(shell sed -n 's/.*"version": *"\([^"]*\)".*/\1/p' "$(TOPDIR)/gbastation/module.json")
BUILD := build_woplay
TICO := $(TOPDIR)/../woplay-snes9x/tico
GBS := $(TOPDIR)/../GBAStationEX
INCLUDES += $(TICO) $(TICO)/../libretro $(TICO)/deps/SPIRV-Reflect $(GBS)/third_party/imgui $(GBS)/third_party/glslang
SLANG_LIBS := $(GBS)/build/switch/third_party/glslang/glslang/libglslang.a $(GBS)/build/switch/third_party/glslang/glslang/libglslang-default-resource-limits.a
WOPLAY_SDK ?= $(TOPDIR)/../GBAStationEX/build/native-switch
DEFINES += -DWOPLAY_MODULE
INCLUDES += $(TOPDIR)/../GBAStationEX/tools/cores/native
WOPLAY_LINK := -Wl,--wrap=main,--wrap=envSetNextLoad,-u,__wrap_envGetHeapOverrideAddr,--wrap=envGetHeapOverrideAddr,--wrap=envGetHeapOverrideSize $(WOPLAY_SDK)/tico-menu.o \
  $(WOPLAY_SDK)/libwoplay_tico.a $(WOPLAY_SDK)/libwoplay_native.a \
  $(WOPLAY_SDK)/sdk/libgbs_emulation.a $(WOPLAY_SDK)/sdk/libgbs_core_common.a -lmbedcrypto
ifeq ($(WOPLAY_EXIT_TRACE),1)
TARGET := woplay-drastic-exitdiag
BUILD := build_woplay_exitdiag
APP_VERSION := $(APP_VERSION)-diag.4
DEFINES += -DWOPLAY_EXIT_TRACE -DWOPLAY_EXIT_TRACE_VERSION=\"$(APP_VERSION)\"
WOPLAY_LINK += -Wl,--wrap=__nx_win_exit,--wrap=fsdevUnmountAll,--wrap=fsExit,--wrap=timeExit \
  -Wl,--wrap=hidExit,--wrap=appletExit,--wrap=smExit,--wrap=__nx_exit,--wrap=nvioctlNvmap_Free
endif
endif

# --- unified renderer host --------------------------------------------------
# The Horizon Mesa SDK provides native NVC0 OpenGL, Zink-on-NVK and loaderless
# Vulkan in one coherent static build.  All renderer implementations are linked
# once and the host selects Vulkan or EGL at runtime from drastic.ini.
DEFINES	+=	-DUSE_VULKAN -DUSE_OPENGL -DVK_USE_PLATFORM_VI_NN
VULKAN_INCLUDE ?= $(MESA_SDK)/include
SOURCES	+=	source/lsfg \
			third_party/lsfg-vk/lsfg-vk-common/src/helpers \
			third_party/lsfg-vk/lsfg-vk-common/src/vulkan \
			third_party/lsfg-vk/lsfg-vk-backend/src \
			third_party/lsfg-vk/lsfg-vk-backend/src/extraction \
			third_party/lsfg-vk/lsfg-vk-backend/src/helpers \
			third_party/lsfg-vk/lsfg-vk-backend/src/shaderchains
INCLUDES	+=	source/lsfg \
			$(VULKAN_INCLUDE) \
			third_party/lsfg-vk/lsfg-vk-common/include \
			third_party/lsfg-vk/lsfg-vk-backend/include \
			third_party/lsfg-vk/lsfg-vk-backend/src

CFLAGS	:=	-Wall -Wextra $(OPTIMIZATION) -DNDEBUG -ffunction-sections -fdata-sections \
			-fno-ident -ffile-prefix-map=$(CURDIR)=. \
			-fmacro-prefix-map=$(CURDIR)=. $(ARCH) $(DEFINES)
CFLAGS	+=	$(INCLUDE)
CXXFLAGS	:= $(CFLAGS) -Wno-missing-field-initializers -std=gnu++20

TicoShaderChain.o TicoSlang.o drastic_slang.o: CXXFLAGS += -DDISABLE_LOGGING -DTICO_FRAME_SLOTS=3 -DTICO_FIXED_QUAD_MVP -DTICO_STB_IMAGE_WRITE_EXTERNAL -DTICO_SHADER_CACHE_DIR=\"sdmc:/WoPlay/system/drastic/cache/slang/\"
ASFLAGS	:=	$(ARCH)
LDFLAGS	=	-specs=$(DEVKITPRO)/libnx/switch.specs $(ARCH) $(OPTIMIZATION) -Wl,-Map,$(notdir $*.map) \
			-Wl,--gc-sections -Wl,--build-id=sha1

STORAGE_LIBS := $(STORAGE_BUILD)/_deps/libsmb2-build/lib/libsmb2.a \
				$(STORAGE_BUILD)/_deps/libusbhsfs-build/liblibusbhsfs.a \
				$(PORTLIBS)/lib/libntfs-3g.a

# nx supplies audren, HID, applet, and filesystem services. DraStic's OpenSL ES
# ABI is implemented directly by the audren-backed source/opensles.c layer.
# Unified EGL embeds both NVC0 and Zink, while the Vulkan renderer calls the
# same loaderless NVK archive directly. Keep the complete static dependency set
# in one rescan group so both runtime paths resolve from a single executable.
LIBDIRS	:= $(MESA_SDK) $(PORTLIBS) $(LIBNX)
LIBS	:= -Wl,-u,vk_icdGetInstanceProcAddr \
		-Wl,-u,vk_icdNegotiateLoaderICDInterfaceVersion -pthread \
		-Wl,--start-group $(WOPLAY_LINK) $(STORAGE_LIBS) $(DEKO_LIBS) $(SLANG_LIBS) -lminizip \
		-l:libGLESv2.a -l:libEGL.a -l:libvulkan.a -l:libglapi.a \
		-l:libmesa_util_c11.a -l:libblake3.a -l:libmesa_util.a \
		-l:libmesa_util_simd.a -l:libxmlconfig.a \
		`$(PREFIX)pkg-config --libs SDL2_image freetype2` \
		-lexpat -lzstd -lz -ldeko3d -lnx -lstdc++ -lm \
		-Wl,--end-group

#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export TOPDIR	:=	$(CURDIR)

absolute_or_local = $(if $(filter /%,$(1)),$(1),$(CURDIR)/$(1))
export VPATH	:=	$(foreach dir,$(SOURCES),$(call absolute_or_local,$(dir))) \
			$(foreach dir,$(DATA),$(call absolute_or_local,$(dir)))

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES	:=	$(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

#---------------------------------------------------------------------------------
# link with g++ so mesa's C++ EGL/GLES pulls in libstdc++
ifeq ($(WOPLAY_MODULE),1)
export VPATH += $(TICO) $(TICO)/deps/SPIRV-Reflect
CPPFILES += TicoShaderChain.cpp TicoSlang.cpp
CFILES += spirv_reflect.c
endif
export LD	:=	$(CXX)

export OFILES_BIN	:=	$(addsuffix .o,$(BINFILES))
export OFILES_SRC	:=	$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES 	:=	$(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN	:=	$(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(call absolute_or_local,$(dir))) \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(LIBSMB2_INCLUDE) -I$(LIBUSBHSFS_INCLUDE) \
			-I$(PORTLIBS)/include/freetype2 \
			-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

ifeq ($(strip $(ICON)),)
	icons := $(wildcard *.jpg)
	ifneq (,$(findstring $(TARGET).jpg,$(icons)))
		export APP_ICON := $(TOPDIR)/$(TARGET).jpg
	else
		ifneq (,$(findstring icon.jpg,$(icons)))
			export APP_ICON := $(TOPDIR)/icon.jpg
		endif
	endif
else
	export APP_ICON := $(TOPDIR)/$(ICON)
endif

ifeq ($(strip $(NO_ICON)),)
	export NROFLAGS += --icon=$(APP_ICON)
endif

ifeq ($(strip $(NO_NACP)),)
	export NROFLAGS += --nacp=$(CURDIR)/$(TARGET).nacp
endif

ifneq ($(APP_TITLEID),)
	export NACPFLAGS += --titleid=$(APP_TITLEID)
endif

.PHONY: $(BUILD) clean all

#---------------------------------------------------------------------------------
all: $(BUILD)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

#---------------------------------------------------------------------------------
clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).nro $(TARGET).nacp $(TARGET).elf DrasticDS.nro
	@rm -f *.o

#---------------------------------------------------------------------------------
else
.PHONY:	all

DEPENDS	:=	$(OFILES:.o=.d)

#---------------------------------------------------------------------------------
all	:	$(OUTPUT).nro

ifeq ($(strip $(NO_NACP)),)
$(OUTPUT).nro	:	$(OUTPUT).elf $(OUTPUT).nacp
ifeq ($(WOPLAY_MODULE),1)
$(OUTPUT).nacp : $(TOPDIR)/gbastation/module.json
ifeq ($(WOPLAY_EXIT_TRACE),1)
$(OUTPUT).nacp exit_trace.o : $(TOPDIR)/Makefile
endif
endif
else
$(OUTPUT).nro	:	$(OUTPUT).elf
endif

# Relink when the prebuilt storage archives change, not only on source edits.
$(OUTPUT).elf	:	$(OFILES) $(STORAGE_LIBS) $(DEKO_LIBS) $(filter %.o %.a,$(WOPLAY_LINK))

$(OFILES_SRC)	: $(HFILES_BIN)

# SPIRV-Reflect also ships a main.cpp in VPATH. Always link the emulator entry point.
main.o: $(TOPDIR)/source/main.c $(TOPDIR)/Makefile
	$(SILENTCMD)$(CC) -MMD -MP -MF $(DEPSDIR)/main.d $(CPPFLAGS) $(CFLAGS) -c $< -o $@ $(ERROR_FILTER)

%.bin.o	%_bin.h :	%.bin
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

#---------------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------------
