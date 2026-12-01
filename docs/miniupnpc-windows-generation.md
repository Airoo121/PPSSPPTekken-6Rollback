# Windows MiniUPnPc header generation

The PPSSPP solution includes `ext/miniupnpc.vcxproj`. Its six configuration-specific
`PreBuildEvent` commands formerly changed into `miniupnp/miniupnpc/msvc` and launched
`genminiupnpcstrings.vbs` through Windows file association. The build chain is
MSBuild -> command shell -> Windows Script Host. A live parent PID was not available
during investigation because the process-query API returned access denied.

The active PPSSPP project now invokes `Tools/gen_miniupnpc_strings.py` directly using
Python 3. Set the MSBuild property `MiniUPnPcPython` to the Python executable path
when it is not available as `python` on PATH. Paths are quoted and independent of
the working directory. Python's exit code propagates as a failed pre-build event.

The generator reads MiniUPnPc's VERSION and template and produces the same
`miniupnpcstrings.h` and `rc_version.h` in the dependency directory. It uses
`sys.getwindowsversion().platform_version` instead of WMI, preserves ASCII/CRLF
output, and writes only changed content. A missing resource header is regenerated
even when the strings header is already current. `--os-version` supports reproducible
verification on non-Windows hosts.

The original upstream standalone Visual Studio projects are not referenced by
PPSSPP.sln and remain unchanged. They still contain their original VBScript rules.
The dependency has not been removed or modified. PPSSPP's existing include paths
still use `ext/miniupnp-build/miniupnpcstrings.h`; this fix does not change its
network identification strings. Android's generation/build paths are unchanged.

Verification compares both generated files byte-for-byte against the original
VBScript's specified output with version 2.2.7 and Windows 10.0.26100, without
executing Windows Script Host. It also checks stable timestamps and recreation of
a missing resource header. No system security or registry settings are changed.
