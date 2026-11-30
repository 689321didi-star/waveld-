GLEW 2.1.0, fixed vendored source distribution.

Upstream: https://github.com/nigels-com/glew/releases/tag/glew-2.1.0
Distribution: https://sourceforge.net/projects/glew/files/glew/2.1.0/

Imported unchanged from the GLEW 2.1.0 source distribution already installed at
`D:/ld/out/deps/glew-source/glew-2.1.0`. Only `src/glew.c`, the four public GL
headers, and the upstream license are needed. `SHA256SUMS` fixes their exact
contents. CMake builds a static library with the current project's compiler and
runtime; no reference-project binary or source path is a build dependency.

See LICENSE.txt and the notices retained in the source and public headers.
