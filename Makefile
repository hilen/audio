AUDIO_OBJECTS = native/audio-arm64.o native/audio-x86_64.o native/audio-wasm32.o

.PHONY: audio
audio: $(AUDIO_OBJECTS)

target/musl-1.2.5/COPYRIGHT:
	mkdir -p target
	curl -fsSL --retry 2 https://musl.libc.org/releases/musl-1.2.5.tar.gz -o target/musl.tar.gz
	printf '%s  %s\n' a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4 target/musl.tar.gz | shasum -a 256 -c -
	tar xf target/musl.tar.gz -C target

native/audio-%.o: native/audio.c native/ha.h native/miniaudio.h native/stb_vorbis.h native/build.sh target/musl-1.2.5/COPYRIGHT
	bash native/build.sh $*
