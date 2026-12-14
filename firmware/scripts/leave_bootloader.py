"""After an upload of the usbdrive build: make the board start the new firmware.

That build runs USB in TinyUSB mode, so PlatformIO reaches the bootloader by
opening the port at 1200 baud (`board_upload.use_1200bps_touch` in
platformio.ini). The Arduino core answers by setting the chip's "force
download boot" flag (bit 0 of RTC_CNTL_OPTION1_REG) and restarting. The flag
survives the reset esptool does after uploading, so the board would stay in
the bootloader instead of running the firmware it just received.

This clears the flag and resets the board once more. Writing 0 when the flag
is not set does nothing, so it is safe after any upload.
"""
Import("env")  # noqa: F821  (provided by PlatformIO)

RTC_CNTL_OPTION1_REG = "0x6000812C"  # ESP32-S3


def leave_bootloader(source, target, env):
    command = " ".join([
        '"$PYTHONEXE"', '"$UPLOADER"',
        "--chip", "esp32s3",
        "--port", '"$UPLOAD_PORT"',
        "--after", "hard_reset",
        "write_mem", RTC_CNTL_OPTION1_REG, "0",
    ])
    return env.Execute(env.VerboseAction(command, "Leaving the bootloader"))


env.AddPostAction("upload", leave_bootloader)  # noqa: F821
