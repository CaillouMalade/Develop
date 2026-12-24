# Windows source and attribution review

The Windows application build uses MSYS2 UCRT64. The candidate workflow verifies tools/release/ucrt64.lock, obtains both platform locks, fetches the evidence archives by SHA-256, and checks the licensed source and notice inputs before packaging. Run the process on a disposable build host. The application needs only the public update key. Use the version associated with the chosen release and never put signing credentials in a build.

The source archive for each final tag must include the exact tag workflow, packaging/windows/develop_portable.py, tools/release/windows_inputs.py, windows.sh, installer.ps1, ucrt64.sh, ucrt64.lock, windows-x64.json, dev-doc/develop/Release.md and this document. The GTK transformation checks both file hashes and changes six embedded SVG export paths in the unsigned pinned DLL. The approved build must use the reviewed libheif and high-depth Kvazaar replacements. Refer to source/rebuild.py and the two patches inside libheif.zip. The source pack for the certificate store includes the exact recipe, MSYS2 and Mozilla provenance, Debian attribution and license texts. The app carries component notices.

For each Rust component extract its evidence ZIP, enter that directory and follow source/rust/README.txt. Use matching MSYS2 Cargo and rustc 1.100.1 for librsvg or 1.87.0 for rav1e. The vendor reconstruction command is

    python -I source/rust/reconstruct.py C:/short/new-directory

It verifies original crate checksums, recreates a local Cargo source directory, checks the effective Cargo.lock, fetches offline and compares Windows dependency graphs. It does not rebuild native DLLs. Cargo's graph identifies selected dependencies. Direct DLL paths and companion archive names are recorded separately. Link-time elimination can remove code. A clean build should receive a new binary review.

The embedded external code and source-mapping notices are versioned separately from the application. The dependency evidence release has no reference to the final lock or its own future commit. The final tag and its matching project source archive identify the exact application revision. Confirm the final archive against the frozen commit before signing. The independent review record must cover every component and all corresponding notices.
