LOCAL_PATH := $(call my-dir)

ifeq ($(strip $(AML_ROOT)),)
    $(error AML_ROOT must point to the AndroidModLoader source checkout)
endif

ifeq ($(strip $(AML_PSDK_ROOT)),)
    $(error AML_PSDK_ROOT must point to the AML Plugin SDK checkout)
endif

include $(CLEAR_VARS)

LOCAL_MODULE := custom_vehicle_aml
LOCAL_SRC_FILES := src/main.cpp
LOCAL_C_INCLUDES += $(AML_ROOT) $(AML_PSDK_ROOT)
LOCAL_CPPFLAGS += -std=c++17 -O2 -DNDEBUG -Wall -Wextra
LOCAL_LDLIBS += -llog

include $(BUILD_SHARED_LIBRARY)
