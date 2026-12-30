# make          build "build/Keyspan Serial.app" for Intel and Apple silicon, signed only for this Mac
# make release  sign it with your Developer ID and have Apple notarize it (NOTARY: a notarytool keychain profile)
# make test     try the adapters that are plugged in, through their internal loopback
NOTARY = notary
USB   = build/libusb-1.0.30
APP   = build/Keyspan Serial.app
FLAGS = -arch x86_64 -arch arm64 -mmacosx-version-min=11.0 -O2 -g
LIBUSB = core descriptor hotplug io strerror sync os/darwin_usb os/events_posix os/threads_posix
OBJS  = $(patsubst %,build/usb/%.o,$(LIBUSB)) build/keyspan.o build/main.o

all: app
app: build/KeyspanSerial src/Info.plist src/AppIcon.icns
	mkdir -p "$(APP)/Contents/MacOS" "$(APP)/Contents/Resources"
	cp build/KeyspanSerial "$(APP)/Contents/MacOS/"
	strip -S "$(APP)/Contents/MacOS/KeyspanSerial"
	cp src/Info.plist "$(APP)/Contents/"
	cp src/AppIcon.icns "$(APP)/Contents/Resources/"
	codesign --force --sign - "$(APP)"

$(USB)/libusb/core.c:
	tools/get-libusb.sh
build/usb/%.o: $(USB)/libusb/core.c
	@mkdir -p $(dir $@)
	clang $(FLAGS) -w -I$(USB)/Xcode -I$(USB)/libusb -c $(USB)/libusb/$*.c -o $@
build/keyspan.o: src/keyspan.c src/keyspan.h $(USB)/libusb/core.c
	clang $(FLAGS) -Wall -Wextra -Wno-unused-parameter -I$(USB)/libusb -c $< -o $@
build/main.o: src/main.m src/keyspan.h $(USB)/libusb/core.c
	clang $(FLAGS) -Wall -fobjc-arc -c $< -o $@
build/KeyspanSerial: $(OBJS)
	clang $(FLAGS) $(OBJS) -framework AppKit -framework ServiceManagement -framework IOKit -framework Security -o $@

signed: app
	codesign --force --options runtime --timestamp --sign "Developer ID Application" "$(APP)"
	codesign --verify --strict "$(APP)"
	cd build && ditto -c -k --keepParent "Keyspan Serial.app" KeyspanSerial.zip
release: signed
	xcrun notarytool submit build/KeyspanSerial.zip --keychain-profile "$(NOTARY)" --wait
	xcrun stapler staple "$(APP)"
	cd build && ditto -c -k --keepParent "Keyspan Serial.app" KeyspanSerial.zip

test: app
	"$(APP)/Contents/MacOS/KeyspanSerial" --test
clean:
	rm -rf build
.PHONY: all app signed release test clean
