/*
 * app_image.S - embeds the untrusted app's raw binary into the TEE image.
 *
 * APP_BIN is the path of the app's flat binary (made with llvm-objcopy
 * -O binary from the app's own ELF), passed by the Makefile with -D. The
 * monitor's linker script places this section at APP_TEXT_BASE, which is
 * exactly the address the app was linked for.
 */
    .section .app_image, "a"
    .incbin APP_BIN
