# Changes

## 0.0.2

- **Soft edges no longer end the program** on a GPU whose driver can't read one texture as two formats, such as Mesa's software Vulkan.
- **No old ink stands in a soft edge** after the sheet of letters has been refilled.
- **`linux/abuse.sh`,** a hard test, is here, and every change has to pass it.
- The example links with zlib too, which some systems need.

## 0.0.1

- The first version.
