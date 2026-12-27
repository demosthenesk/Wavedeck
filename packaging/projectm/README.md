# libprojectM in Wavedeck

Wavedeck's MilkDrop window uses [libprojectM](https://github.com/projectM-visualizer/projectm) 4.1.8 to render presets. It is bundled inside the Wavedeck AppImage, so users do not need to install anything.

- **License:** libprojectM is licensed under the GNU Lesser General Public License v2.1 (see `LICENSE.txt` / `COPYING`). It ships as a separate shared library (`libprojectM-4.so.4`), loaded at run time with ctypes, so you can replace it with your own build.
- **Source:** the upstream release tarball `libprojectM-4.1.8.tar.gz`, from https://github.com/projectM-visualizer/projectm/releases/tag/v4.1.8.
- **Modification:** one patch, `projectm-4.1.8-wavedeck-fbo.patch`. It makes `projectm_opengl_render_frame()` draw the final image into the framebuffer the caller has bound, instead of always using framebuffer 0. Wavedeck renders into its own offscreen framebuffer and copies the frame to the window.
- **Rebuild:** `bash packaging/projectm/build-projectm.sh [prefix]` downloads the release, applies the patch and builds the library. `packaging/build-appimage.sh` then picks it up from `PROJECTM_PREFIX`.
