# Compile the caller of USBD_CDC_ClearBuffer without LTO; otherwise LTO inlines the
# faulty function before the linker's --wrap can replace it (see src/main.cpp).
Import("env")

env.AddBuildMiddleware(
    lambda env, node: env.Object(node, CCFLAGS=env["CCFLAGS"] + ["-fno-lto"]),
    "*usbd_cdc_if.c",
)
