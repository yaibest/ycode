# Changelog

One file a version and language: `<version>.en.md`, `<version>.zh.md`. They are what the website's changelog shows
(ycode-site's `scripts/sync-from-ycode.py` copies them), written for people who use ycode, not for its developers:
what is new, what got better, what was fixed. Front matter: `version`, `date` (YYYY-MM-DD; the planned day until it is
released), `released` (false until the tag is pushed). A release adds its files here in the same commit that changes the
version in `CMakeLists.txt`.

The app carries them too (docs/releasing.md "更新内容"): CMake compiles them in, and the first start after an update says
so in a toast whose line is the first sentence of the first paragraph, with a button for the panel that shows the versions
up to the one running. So the first paragraph is the summary (the update dialog shows it too), and its first sentence
should stand on its own.
