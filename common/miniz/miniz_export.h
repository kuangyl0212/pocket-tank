/* miniz_export.h — stub for the export macro miniz's CMake would generate.
 *
 * Upstream (miniz 3.1.2, CMakeLists.txt: generate_export_header(miniz)) writes
 * this header with MINIZ_EXPORT set to the shared-library import/export
 * attribute. We link miniz as a plain static archive on both targets, so the
 * macro is empty. Keep this in lockstep with the upstream build if the real
 * generated header is ever restored.
 */
#ifndef MINIZ_EXPORT_H
#define MINIZ_EXPORT_H

#define MINIZ_EXPORT

#endif
