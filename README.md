# Audio

Use `audio.open_stream` for a file or `audio.memory_stream` for encoded bytes.
The package includes the decoders and mixer. The runtime handles the audio devices.
An offline mixer renders samples without opening a device.

For a source build, set `HILEN_STD` to the compiler's `std` directory and run
`make audio` before building the library. Put `clang`, `lld` and `llvm-nm` on the search path.
