OpenGL Mathematics (GLM) 1.0.1, fixed vendored upstream release headers.

Upstream release: https://github.com/g-truc/glm/releases/tag/1.0.1
Source tag: https://github.com/g-truc/glm/tree/1.0.1/glm

The local reference installation's directory name did not match its embedded
version, so these 429 files were imported directly from the official `1.0.1`
tag rather than relying on that directory name. `SHA256SUMS` fixes the exact
vendored contents. Builds are offline and do not read the reference project.

GLM is used under its MIT license; see glm/copying.txt. Display math uses explicit
double vectors and matrices. No GLM precision or handedness macros affect the
Wave3D numerical solver.
