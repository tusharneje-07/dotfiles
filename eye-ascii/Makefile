CXX ?= g++
PKG_CONFIG ?= pkg-config
OPENCV_PKG ?= opencv4
CXXFLAGS ?= -O2 -Wall -Wextra -Wpedantic
CXXFLAGS += -std=c++17

FAST_TARGET = eye_tracker
CAMERA_TARGET = eye_tracker-camera
FAST_SOURCE = eye_tracker.cpp
CAMERA_SOURCE = eye_tracker-camera.cpp
OPENCV_AVAILABLE := $(shell $(PKG_CONFIG) --exists $(OPENCV_PKG) 2>/dev/null && echo yes)

# The default executable is deliberately built without OpenCV. This means
# --random, --random-once and --point start without loading OpenCV shared libs.
.PHONY: all fast camera clean help

all: fast
ifeq ($(OPENCV_AVAILABLE),yes)
# Build camera support automatically when OpenCV development files exist.
all: camera
endif

fast: $(FAST_TARGET)

$(FAST_TARGET): $(FAST_SOURCE)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ $<

# Build this optional backend only when you need live RGB + IR camera tracking.
camera: $(CAMERA_TARGET)

$(CAMERA_TARGET): $(CAMERA_SOURCE)
	@$(PKG_CONFIG) --exists $(OPENCV_PKG) 2>/dev/null || { \
		echo "OpenCV development files not found: pkg-config package '$(OPENCV_PKG)' is required." >&2; \
		exit 1; \
	}
	$(CXX) $(CXXFLAGS) $$($(PKG_CONFIG) --cflags $(OPENCV_PKG)) $(LDFLAGS) -o $@ $< $$($(PKG_CONFIG) --libs $(OPENCV_PKG))

clean:
	rm -f $(FAST_TARGET) $(CAMERA_TARGET)

help:
	@echo "Targets:"
	@echo "  make          Build fast eye_tracker (no OpenCV dependency)"
	@echo "  make camera   Build optional eye_tracker-camera backend (requires OpenCV)"
	@echo "  make clean   Remove both binaries"
	@echo
	@echo "Fast modes: ./eye_tracker ascii --random 1000"
	@echo "Camera mode: ./eye_tracker ascii --device /dev/video0 --ir-device /dev/video2"
