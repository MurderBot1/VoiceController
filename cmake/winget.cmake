# C++/WinRT headers for the WinGet COM API (Microsoft.Management.Deployment), generated from the metadata Microsoft
# publishes for it. Only the metadata is used: the server is App Installer, which is part of Windows.
FetchContent_Declare(winget_interop
    URL https://api.nuget.org/v3-flatcontainer/microsoft.windowspackagemanager.cominterop/1.29.380/microsoft.windowspackagemanager.cominterop.1.29.380.nupkg
    URL_HASH SHA256=09656d66cf4f5d101ea4ed3fedb0733ca76fa224dfe6ad758be247903e9de696
    DOWNLOAD_NAME winget_interop.zip
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(winget_interop)

# The generator must match the C++/WinRT headers of the Windows SDK being compiled against.
set(VC_SDK_VERSION "${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}")
if(NOT VC_SDK_VERSION)
    set(VC_SDK_VERSION "$ENV{WindowsSDKVersion}")
    string(REPLACE "\\" "" VC_SDK_VERSION "${VC_SDK_VERSION}")
endif()
find_program(VC_CPPWINRT cppwinrt
    HINTS "${CMAKE_WINDOWS_KITS_10_DIR}/bin/${VC_SDK_VERSION}/x64"
          "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/bin/${VC_SDK_VERSION}/x64"
    REQUIRED)
set(VC_WINGET_GEN ${CMAKE_BINARY_DIR}/generated/winget)
if(NOT EXISTS ${VC_WINGET_GEN}/winrt/Microsoft.Management.Deployment.h)
    execute_process(COMMAND ${VC_CPPWINRT} -input ${winget_interop_SOURCE_DIR}/lib/uap10.0/Microsoft.Management.Deployment.winmd
                            -reference ${VC_SDK_VERSION} -output ${VC_WINGET_GEN}
                    COMMAND_ERROR_IS_FATAL ANY)
endif()

# An unpackaged process can only use the API's interfaces with this metadata file next to its exe, so the exe carries
# it (resource 400) and writes it there when first needed (tools/winget_win.cpp). The exe stays a single download.
file(WRITE ${CMAKE_BINARY_DIR}/generated/winget_metadata.rc.in
     "400 RCDATA \"${winget_interop_SOURCE_DIR}/lib/uap10.0/Microsoft.Management.Deployment.winmd\"\n")
configure_file(${CMAKE_BINARY_DIR}/generated/winget_metadata.rc.in ${CMAKE_BINARY_DIR}/generated/winget_metadata.rc COPYONLY)
