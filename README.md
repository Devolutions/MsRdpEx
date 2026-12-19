# Microsoft RDP Extensions (MsRdpEx)

## Installation

Download and install the latest MsRdpEx MSI package [GitHub releases](https://github.com/Devolutions/MsRdpEx/releases).

After installation, the launcher executables and API hooking DLL can be found in "%ProgramFiles%\Devolutions\MsRdpEx":

![MsRdpEx Installed](./images/MsRdpEx_installed.png)

The installer automatically associates .RDP files with mstscex, and .RDPW files with msrdcex, so you can get started right away. Simply revert the file type association to use the original Microsoft Remote Desktop Clients without the extensions, or launch mstsc.exe/msrdc.exe manually.

This repository also contains a C# [nuget package](https://www.nuget.org/packages/Devolutions.MsRdpEx) that can be used to consume the RDP ActiveX interface with or without API hooking, along with launching mstsc.exe or msrdc.exe as external processes using MsRdpEx.dll.

### COM interop selection

The package targets .NET Framework 4.8 and .NET 10 on Windows (`net10.0-windows`).
It selects legacy COM interop by default, preserving the original
`Interop.MSTSCLib.dll` and `AxInterop.MSTSCLib.dll` APIs for both targets.
Generated COM interop and Avalonia hosting require .NET 10 or later:

```xml
<PackageReference Include="Devolutions.MsRdpEx" Version="..." />
```

Set `MsRdpExComInterop` to `Generated` to reference the source-generated, NativeAOT-compatible `Interop.MSTSCLib.Generated.dll` instead:

```xml
<PropertyGroup>
  <MsRdpExComInterop>Generated</MsRdpExComInterop>
</PropertyGroup>
```

For a WinForms ActiveX host alongside the standalone generated projection, set `MsRdpExGeneratedWinForms` separately:

```xml
<PropertyGroup>
  <MsRdpExComInterop>Generated</MsRdpExComInterop>
  <MsRdpExGeneratedWinForms>true</MsRdpExGeneratedWinForms>
  <UseWindowsForms>true</UseWindowsForms>
</PropertyGroup>
```

This adds `Interop.MSTSCLib.Generated.WinForms.dll`, whose `MsRdpEx.WinForms.GeneratedRdpClientHost` hosts a generated RDP proxy with a configurable CLSID, ActiveX DLL name, and optional MsRdpEx DLL path; call `GetClient<T>()` after the control is created. It is a WinForms-only feature and is not NativeAOT-compatible.

`GeneratedWinForms` remains available for applications moving to the generated projection that require its `AxMSTSCLib` wrapper types. Existing legacy `AxMSTSCLib` consumers remain on the default `Legacy` mode. Set `MsRdpExComInterop` to `None` when an application needs neither interop assembly.

The core package does not require the Windows Forms framework. Applications using
`Legacy`, `GeneratedWinForms`, or `MsRdpExGeneratedWinForms=true` must enable
`UseWindowsForms=true` themselves; generated COM-only and Avalonia consumers do not
need it.

Packages that ship generated assets expose `MsRdpExGeneratedInteropSupported=true`, `MsRdpExGeneratedWinFormsInteropSupported=true`, and `MsRdpExGeneratedWinFormsHostSupported=true` after the package targets are imported. Selecting a generated mode or host validates that its assembly is present and fails with a clear package capability error otherwise.

#### Legacy and generated API compatibility

`Generated` preserves the public `MSTSCLib` interface names and enums from the legacy assembly. It uses source-generated COM interfaces internally, so raw `MsRdpEx.Interop` interfaces expose explicit `GetX` and `SetX` methods; use the `MSTSCLib` compatibility interfaces and extensions for property-shaped APIs. `MSTSCLibExtensions` provides conventional methods for extended-settings values, endpoint and publisher-certificate-chain configuration, byte-preserving load-balance information, generated interface conversion, and drive, device, and camera collection lookups.

Use `RdpClientFactory.CreateClient10()` to activate the Microsoft RDP Client Control version 11 without legacy coclasses. The returned compatibility interface can use `Subscribe()` to obtain an `RdpClientEventSubscription`; dispose it to unadvise the COM connection point. The subscription exposes all legacy `IMsTscAxEvents` callbacks as managed events, including mutable confirmation, public-key, and auto-reconnect response event arguments for COM by-ref callbacks. This runtime API requires Windows and an apartment-threaded caller.

The NativeAOT package-consumer fixture accepts `--com-integration` to check activation, generated proxy invocation, and event Advise/Unadvise behavior without opening a remote connection. It exits with code `77` and prints `SKIPPED` when the RDP Client Control version 11 is not registered.

The generated assets deliberately do not provide legacy COM coclasses (such as `MsRdpClient10Class`), classic `*_Event`/`SinkHelper` event helpers, or MIDL implementation-detail types. Use `Legacy` when an application needs those APIs. The additive WinForms host has the same generated interop boundary; `GeneratedWinForms` instead adds the older `AxMSTSCLib` host controls.

The legacy and generated assets define overlapping `MSTSCLib` type names and cannot be referenced by the same application. Select exactly one `MsRdpExComInterop` mode per project.

### Avalonia RDP view

Avalonia 12 applications can enable the reusable, bitmap-backed
`Devolutions.MsRdpEx.Avalonia.RdpClientView` from the same NuGet package:

```xml
<PropertyGroup>
  <MsRdpExAvalonia>true</MsRdpExAvalonia>
</PropertyGroup>

<ItemGroup>
  <PackageReference Include="Avalonia" Version="12.1.1" />
  <PackageReference Include="Devolutions.MsRdpEx" Version="..." />
</ItemGroup>
```

`MsRdpExAvalonia=true` selects the generated COM projection and references the
packaged `Devolutions.MsRdpEx.Avalonia.dll`. The consuming application keeps
its normal Avalonia package references, so Avalonia is not imposed on existing
WinForms or .NET Framework consumers. `RdpClientView` is an Avalonia
`NativeControlHost`: it parents a real, visible Win32 child window inside the
Avalonia window and activates the RDP ActiveX control in it through MsRdpEx's
own OLE client-site and in-place-site implementation (no Windows Forms
`AxHost` or ATL hosting helpers). The control renders directly to the screen
and receives native keyboard and mouse input — no off-screen HWND, no
framebuffer copy, and no synthetic input forwarding. Use
`Connect(RdpConnectionSettings)` for the convenience API, or `GetClient<T>()`
after `ClientReady` for direct generated MSTSCLib configuration.

## Extended .RDP File Options

MsRdpEx processes additional .RDP file options that are not normally supported by mstsc.exe:

| RDP setting                        | Description            | Values                 | Default value          |
|------------------------------------|------------------------|------------------------|:----------------------:|
| KDCProxyURL:s:value | Kerberos KDC Proxy HTTPS URL | KDC Proxy HTTPS *URL*, not using error-prone KDCProxyName format, and unrestricted in length, like https://<hostname>:443/KdcProxy | - |
| UserSpecifiedServerName:s:value | Server name used for TLS and Kerberos server validation | explicit server name (usually the machine FQDN) | same as DNS hostname used for RDP server |
| EnableMouseJiggler:i:value | Enable RDP mouse jiggler | 0/1 | 0 |
| MouseJigglerInterval:i:value | RDP mouse jiggler interval in seconds | Interval in seconds | 60 |
| MouseJigglerMethod:i:value | RDP mouse jiggler method | 0/1 | 0 |
| AllowBackgroundInput:i:value | Allow background input events when window is not in focus | 0/1 | 0 |
| EnableRelativeMouse:i:value | Enable relative mouse mode | 0/1 | 0 |
| DisableCredentialsDelegation:i:value | Disable CredSSP credential delegation | 0/1 | 0 |
| RedirectedAuthentication:i:value | Enable Remote Credential Guard | 0/1 | 0 |
| RestrictedLogon:i:value | Enable Restricted Admin Mode | 0/1 | 0 |
| DisableUDPTransport:i:value | Disable RDP UDP transport (TCP only) | 0/1 | 0 |
| ConnectToChildSession:i:value | Connect to child session | 0/1 | 0 |
| EnableHardwareMode:i:value | Disable DirectX client presenter (force GDI client presenter) | 0/1 | 1 |
| ClearTextPassword:s:value | Target RDP server password - use for testing only | Insecure password | - |
| GatewayPassword:s:value | RD Gateway server password - use for testing only | Insecure password | - |
| KerbCertificateLogon:i:value | Hand LSASS a KERB_CERTIFICATE_LOGON for smart card logon (see below) | 0/1 | 0 |

### Smart card certificate logon (KerbCertificateLogon)

When a smart card certificate and its PIN are both pre-supplied (an unattended logon, with no
interactive prompt), the CredSSP/SSPI credential that reaches LSASS can take a code path in
`tspkg` that calls `CryptAcquireCertificatePrivateKey` without
`CRYPT_ACQUIRE_ALLOW_NCRYPT_KEY_FLAG`, which fails for keys backed by a CNG/NCrypt key storage
provider (the common case for smart cards). The interactive Windows credential prompt is not
affected, because it packs the credential as a `KERB_CERTIFICATE_LOGON` structure that `tspkg`
handles on a different path.

Setting `KerbCertificateLogon:i:1` opts the session in to a client-side workaround: MsRdpEx hooks
`AcquireCredentialsHandleW` and, for the matching session, hands LSASS a `KERB_CERTIFICATE_LOGON`
credential (`CredsspCertificateCreds`). It obtains it either by:

- **synthesizing** it from the session's marshaled certificate user name and PIN — used when the
  host does not pass the credential in-band, such as the in-process RDP ActiveX control; or
- **rewriting** a marshaled smart card credential that is already present in the
  `AcquireCredentialsHandleW` auth data — such as the out-of-process `mstsc.exe` case.

The workaround is strictly opt-in and stays inert unless a PIN is available: with no PIN the
credential is left untouched so the normal Windows prompt path is used. It only activates for a
marshaled certificate credential; any other credential is passed through unchanged.

The credential is passed on exactly as `CredPackAuthenticationBufferW` produced it. The provider and
container names it records come from the certificate, and the server resolves them through the redirected
reader — so the same smart card middleware has to be installed on the remote host as on the client. A
mismatch surfaces as *"the key container does not exist on the smart card"*.

`KerbCertificateLogon` is independent of `PasswordContainsSCardPin`. The latter is the stock RDP
setting that tells the client the password field holds a smart card PIN, so that a smart card
credential is delegated to the remote and no prompt is shown; a connection manager doing an
unattended certificate + PIN logon typically sets both.

The captured PIN is kept only for the lifetime of the connection, encrypted in memory with DPAPI
(`CryptProtectMemory`), decrypted only transiently while the credential is built, and zeroed
before it is released. No PINs, passwords, or certificate bytes are logged.

Set the `MSRDPEX_SSPI_SMARTCARD_DEBUG=1` environment variable to emit additional (secret-free)
CredSSP credential metadata to the log while diagnosing smart card logon issues.

## Extended RDP client logs

MsRdpEx also supports extended logging controlled by environment variables:

```powershell
$Env:MSRDPEX_LOG_ENABLED="1"
$Env:MSRDPEX_LOG_LEVEL="DEBUG"
.\mstscex.exe <destination.rdp>
```

If you don't pass a .RDP file, the mstsc.exe GUI will launch normally, but you won't be able to leverage any of the extended MsRdpEx .RDP file options. The default log file path location is in "%LocalAppData%\MsRdpEx\MsRdpEx.log". You can override log settings using the MSRDPEX_LOG_LEVEL and MSRDPEX_LOG_FILE_PATH environment variables:

```powershell
$Env:MSRDPEX_LOG_ENABLED="1"
$Env:MSRDPEX_LOG_LEVEL="TRACE"
$Env:MSRDPEX_LOG_FILE_PATH="C:\Windows\Temp\MsRdpEx.log"
.\mstscex.exe
```

The trace log level is extremely verbose, so it should only be used when necessary. The MsRdpEx logging is very helpful in understanding the Microsoft RDP client internals.

### RD Gateway isolation

RPC binding isolation is enabled by default for Microsoft RDP ActiveX gateway
connections using `ncacn_http`. It resolves a confirmed case where the second
connection in the same process failed while the first remained connected.
Hosts can disable it process-wide with `RdpCoreApi.GatewayIsolationEnabled = false`
before connecting. See [gateway isolation](tests/logging/GatewayIsolation.md) for
scope, compatibility, lifecycle and validation details. Native logging is not required.

## IronRDP ActiveX (ironrdpax.dll)

`ironrdpax.dll` is the [IronRDP](https://github.com/Devolutions/IronRDP) RDP ActiveX control from the `ironrdp-activex` crate, taken prebuilt from its `ironrdp-activex-v<version>` releases. It accepts the Microsoft RDP client CLSIDs and implements the MsRdpEx extensions natively, so MsRdpEx does not hook or wrap it:

- No API hooks are attached and the control's class factory is returned unchanged: there is no extended-settings interception and no access to private object layouts. In `mstsc.exe` (`mstscex.exe`), MsRdpEx only redirects the `mstscax.dll` load (`LoadLibraryW`/`LoadLibraryExW`) to itself, because `mstsc.exe` loads the control directly.
- Extended settings and recording options are set with the control's own `IMsRdpExtendedSettings::put_Property`, using the MsRdpEx property names.
- The control implements `IMsRdpExInstance` (output mirroring, recording, shadow bitmap, cursor and mouse position) and `IMsRdpExFrameSource`, which the `MsRdpEx_OutputMirrorCapture_*` exports use.

Select IronRDP with `MSRDPEX_AXNAME=ironrdp` (or `ironrdpax`), with an `AxName` of `ironrdp` in `AxHostEx` or `GeneratedRdpClientHost`, or with an ActiveX name or `MSRDPEX_MSTSCAX_DLL` path whose file name is `ironrdpax.dll`. MsRdpEx loads `MSRDPEX_IRONRDPAX_DLL` if set, otherwise `ironrdpax.dll` next to `MsRdpEx.dll`. Hosts that activate without `MsRdpEx.dll` look for `MSRDPEX_IRONRDPAX_DLL`, then `ironrdpax.dll` in the application directory, then `runtimes\win-<arch>\native\ironrdpax.dll`.

The NuGet package contains `ironrdpax.dll` for win-x64 and win-arm64. `MsRdpExIronRdpAx` defaults to `false`, so the DLL is not copied to build or publish output. To deploy it, add this to the consuming project:

```xml
<PropertyGroup>
  <MsRdpExIronRdpAx>true</MsRdpExIronRdpAx>
</PropertyGroup>
```

This setting controls deployment, not which control the application activates. When enabled, `ironrdpax.dll` goes **beside the native `MsRdpEx.dll`** for the same architecture:

| Project | `MsRdpEx.dll` and `ironrdpax.dll` |
|---|---|
| With a `win-x64` or `win-arm64` runtime identifier | Build or publish output root |
| Without a runtime identifier (.NET AnyCPU, .NET Framework libraries) | `runtimes\win-x64\native` and `runtimes\win-arm64\native` |
| Publishing with `PreserveStoreLayout=true` | The package's `runtimes\win-<arch>\native` directory under the store layout |

There is no x86 `ironrdpax.dll`. Requesting it for an x86 runtime produces a warning. SDK-style .NET Framework executables default to an x86 runtime unless you target another architecture, such as `PlatformTarget=x64`. `MsRdpExIronRdpAxSupported` is `true` when the selected package contains `ironrdpax.dll`; otherwise `MsRdpExIronRdpAx=true` fails the build.

MsRdpEx attaches its hooks when it loads unless IronRDP is already selected, so set `MSRDPEX_AXNAME=ironrdp` before the first MsRdpEx use for a hook-free process. If a Microsoft ActiveX is activated later in the same process, MsRdpEx attaches its hooks at that point, unless they were disabled with `MSRDPEX_HOOK_ENABLED=0` or `RdpCoreApi.AxHookEnabled = false`.

Recording and output mirroring properties (set them before the first frame):

| Property | Type | Description |
|---|---|---|
| `OutputMirrorEnabled` | `VT_BOOL` | Mirror the session output (implied by the recording options below). |
| `VideoRecordingEnabled` | `VT_BOOL` | Record WebM video. Requires `xmf.dll`, which is not in the NuGet package: set `MSRDPEX_XMF_DLL` to an absolute path or place `xmf.dll` next to `ironrdpax.dll`. Enabling fails without the encoder. |
| `DumpBitmapUpdates` | `VT_BOOL` | Write `frame_NNNN.bmp` files and `frame_meta.psv`. |
| `VideoRecordingCursor` | `VT_BOOL` | Draw the cursor in the video (default off). |
| `VideoRecordingQuality` | `VT_I4` | 1 to 10 (default 5). |
| `VideoRecordingFrameRate` | `VT_I4` | 0 to 30 (default 0). |
| `RecordingPath` | `VT_BSTR` | Absolute directory; empty uses `%LocalAppData%\MsRdpEx\recordings`. Output is `<path>\<session id>\recording-N.webm` and `recording.json`. |
| `RecordingSessionId` | `VT_BSTR` | Recording GUID; empty uses the session ID. |
| `RecordingPipeName` | `VT_BSTR` | Local named pipe that receives raw WebM per connection instead of files. A reader that blocks a write for 2 seconds stops the output with `HRESULT_FROM_WIN32(ERROR_TIMEOUT)` in `RecordingError`. |
| `RecordingError` | `VT_I4` | Read-only HRESULT of an asynchronous recording failure, or 0. |

Disable recording outputs before disabling `OutputMirrorEnabled`. Disconnecting finalizes the recording and, unlike the Microsoft controls, turns `OutputMirrorEnabled`, `DumpBitmapUpdates` and `VideoRecordingEnabled` off (automatic reconnection keeps them): enable them again and set a new `RecordingSessionId` for disk capture before reconnecting the same control. A failed output reads back as disabled: check `RecordingError`, set the failed output to false, and set a new `RecordingSessionId` before retrying disk capture. `ConnectToChildSession`, `IgnoreAuthenticationLevel` and `EnableHardwareMode=true` return `E_NOTIMPL`.

## Public ActiveX backends

Set `MSRDPEX_AX_BACKEND=public` for another non-Microsoft `mstscax`-compatible replacement selected by `MSRDPEX_MSTSCAX_DLL`. MsRdpEx continues to load the replacement DLL and forward its public COM class factory, but does not inspect the replacement client's undocumented Microsoft object layout. (`ironrdpax.dll` uses the IronRDP backend above instead.)

Public mode intentionally disables private extended-settings/property hooks and extended `.RDP` option processing, input/output window association (including output mirroring and recording), SSPI session correlation, and other features that depend on Microsoft private ActiveX internals. The default `private` mode retains standard `mstscax.dll` behavior. Any explicit backend value other than `public` retains private mode; a `MSRDPEX_MSTSCAX_DLL` named `ironrdpax.dll` defaults to public mode when the backend option is unset.

## Building from source

Generate the Visual Studio project files for your target platform:

```powershell
mkdir build-x64 && cd build-x64
cmake -G "Visual Studio 18 2026" -A x64 ..
```

Open the Visual Studio solution or build it from the command-line:

```powershell
cmake --build . --config Release
```

You should now have mstscex.exe and MsRdpEx.dll.

To download the prebuilt `ironrdpax.dll` from an IronRDP release and stage it in `dependencies\MsRdpEx\<arch>` for the NuGet package:

```powershell
.\scripts\ironrdpax.ps1                                   # x64 and arm64 from release ironrdp-activex-v0.1.0
.\scripts\ironrdpax.ps1 -Version 0.1.0 -Arch x64          # a specific release and architecture
.\scripts\ironrdpax.ps1 -IronRdpAxDirectory ..\IronRDP\target\ironrdp-activex # local IronRDP build-runtimes.ps1 output
```

The script verifies each archive against the release's `checksums` file. The default `-Version` and the package workflow's `ironrdpax-version` input name the same release; update both together.
