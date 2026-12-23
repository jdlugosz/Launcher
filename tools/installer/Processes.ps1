# Launcher (support tools) - tools/installer/Processes.ps1
# <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.
#
# Provides native Windows process discovery and handles that pin a specific
# process instance so callers can verify its identity, request a graceful close,
# and wait for exit. The PowerShell pipe client speaks Connect v2 to a pinned drawer.

#requires -Version 5.1

function Initialize-LauncherLifecycleNative {
    if ('LauncherSetup.RunningProcess' -as [type]) { return }
    $definitions = @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Security.Principal;
using System.Text;
namespace LauncherSetup {
    public sealed class ProcessCandidate {
        public int ProcessId { get; internal set; }
        public string Name { get; internal set; }
        public string ExecutablePath { get; internal set; }
        public int? SessionId { get; internal set; }
        public DateTime? CreationDate { get; internal set; }
        public string OwnerSid { get; internal set; }
        public string Owner { get; internal set; }
        public string[] Issues { get; internal set; }
    }
    public sealed class RunningProcess : IDisposable {
        IntPtr handle;
        public int ProcessId { get; private set; }
        public string Path { get; private set; }
        public string OwnerSid { get; private set; }
        public int SessionId { get; private set; }
        public DateTime CreationTimeUtc { get; private set; }
        [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)]
        struct ProcessEntry {
            public uint size, usage, processId;
            public UIntPtr defaultHeapId;
            public uint moduleId, threads, parentProcessId;
            public int priority;
            public uint flags;
            [MarshalAs(UnmanagedType.ByValTStr, SizeConst=260)] public string name;
        }
        delegate bool WindowVisitor(IntPtr window, IntPtr argument);
        [DllImport("kernel32.dll", SetLastError=true)] static extern IntPtr CreateToolhelp32Snapshot(uint flags, uint process);
        [DllImport("kernel32.dll", EntryPoint="Process32FirstW", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool Process32First(IntPtr snapshot, ref ProcessEntry entry);
        [DllImport("kernel32.dll", EntryPoint="Process32NextW", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool Process32Next(IntPtr snapshot, ref ProcessEntry entry);
        [DllImport("kernel32.dll", SetLastError=true)] static extern IntPtr OpenProcess(uint access, bool inherit, int id);
        [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool QueryFullProcessImageName(IntPtr process, uint flags, StringBuilder path, ref int length);
        [DllImport("kernel32.dll", SetLastError=true)] static extern bool GetProcessTimes(IntPtr process, out long created, out long exited, out long kernel, out long user);
        [DllImport("kernel32.dll", SetLastError=true)] static extern bool ProcessIdToSessionId(int process, out int session);
        [DllImport("kernel32.dll", SetLastError=true)] static extern uint WaitForSingleObject(IntPtr handle, uint milliseconds);
        [DllImport("advapi32.dll", SetLastError=true)] static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);
        [DllImport("user32.dll", SetLastError=true)] static extern bool EnumWindows(WindowVisitor visitor, IntPtr argument);
        [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr window, StringBuilder name, int count);
        [DllImport("user32.dll", SetLastError=true)] static extern IntPtr SendMessageTimeout(IntPtr window, uint message, IntPtr word, IntPtr data, uint flags, uint milliseconds, out IntPtr result);
        static string NativeError(string action, int error) {
            return action + ": " + new Win32Exception(error).Message;
        }
        static ProcessCandidate Inspect(ProcessEntry entry) {
            ProcessCandidate candidate = new ProcessCandidate();
            candidate.ProcessId = unchecked((int)entry.processId); candidate.Name = entry.name;
            List<string> issues = new List<string>();
            IntPtr process = OpenProcess(0x101000, false, candidate.ProcessId);
            if (process == IntPtr.Zero) {
                int error = Marshal.GetLastWin32Error();
                if (error == 87) return null; // The snapshot candidate has already exited.
                candidate.Issues = new string[] { NativeError("Cannot open the process for inspection", error) };
                return candidate;
            }
            try {
                if (WaitForSingleObject(process, 0) == 0) return null;
                try {
                    StringBuilder path = new StringBuilder(32768); int length = path.Capacity;
                    if (QueryFullProcessImageName(process, 0, path, ref length)) candidate.ExecutablePath = path.ToString();
                    else issues.Add(NativeError("Cannot read the executable path", Marshal.GetLastWin32Error()));
                    long created, exited, kernel, user;
                    if (GetProcessTimes(process, out created, out exited, out kernel, out user)) candidate.CreationDate = DateTime.FromFileTimeUtc(created);
                    else issues.Add(NativeError("Cannot read the process creation time", Marshal.GetLastWin32Error()));
                    int session;
                    if (ProcessIdToSessionId(candidate.ProcessId, out session)) candidate.SessionId = session;
                    else issues.Add(NativeError("Cannot read the process session", Marshal.GetLastWin32Error()));
                    IntPtr token;
                    if (OpenProcessToken(process, 8, out token)) {
                        try {
                            using (WindowsIdentity identity = new WindowsIdentity(token)) {
                                candidate.OwnerSid = identity.User.Value;
                                // Account-name lookup can be unavailable even when the token SID is readable.
                                try { candidate.Owner = identity.Name; }
                                catch { candidate.Owner = candidate.OwnerSid; }
                            }
                        } catch (Exception error) { issues.Add("Cannot read the process owner: " + error.Message); }
                        finally { CloseHandle(token); }
                    } else issues.Add(NativeError("Cannot read the process owner token", Marshal.GetLastWin32Error()));
                } catch (Exception error) { issues.Add("Cannot inspect the process: " + error.Message); }
                uint state = WaitForSingleObject(process, 0);
                if (state == 0) return null;
                if (state == 0xffffffff) issues.Add(NativeError("Cannot check whether the process exited", Marshal.GetLastWin32Error()));
            } finally { CloseHandle(process); }
            candidate.Issues = issues.ToArray();
            return candidate;
        }
        public static ProcessCandidate[] Candidates() {
            IntPtr snapshot = CreateToolhelp32Snapshot(2, 0); // TH32CS_SNAPPROCESS; no process or module access needed.
            if (snapshot == new IntPtr(-1)) {
                int error = Marshal.GetLastWin32Error();
                throw new Win32Exception(error, NativeError("Cannot list running processes", error));
            }
            List<ProcessCandidate> candidates = new List<ProcessCandidate>();
            try {
                ProcessEntry entry = new ProcessEntry(); entry.size = (uint)Marshal.SizeOf(typeof(ProcessEntry));
                bool available = Process32First(snapshot, ref entry);
                while (available) {
                    if (entry.name.StartsWith("Launcher", StringComparison.OrdinalIgnoreCase) &&
                        entry.name.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) &&
                        entry.name.IndexOf("backup", StringComparison.OrdinalIgnoreCase) < 0) {
                        ProcessCandidate candidate = Inspect(entry);
                        if (candidate != null) candidates.Add(candidate);
                    }
                    available = Process32Next(snapshot, ref entry);
                }
                int error = Marshal.GetLastWin32Error();
                if (error != 18) throw new Win32Exception(error, NativeError("Cannot finish listing running processes", error));
            } finally { CloseHandle(snapshot); }
            return candidates.ToArray();
        }
        public static RunningProcess Pin(int id) {
            IntPtr process = OpenProcess(0x101000, false, id); // query limited information and synchronize
            if (process == IntPtr.Zero) {
                int error = Marshal.GetLastWin32Error();
                if (error == 87) return null; // Process has already exited.
                throw new Win32Exception(error, "Cannot inspect running Launcher process " + id + ".");
            }
            RunningProcess pinned = new RunningProcess();
            pinned.handle = process;
            try {
                if (WaitForSingleObject(process, 0) == 0) { pinned.Dispose(); return null; }
                StringBuilder path = new StringBuilder(32768); int length = path.Capacity;
                long created, exited, kernel, user; int session; IntPtr token;
                if (!QueryFullProcessImageName(process, 0, path, ref length) ||
                    !GetProcessTimes(process, out created, out exited, out kernel, out user) ||
                    !ProcessIdToSessionId(id, out session) || !OpenProcessToken(process, 8, out token)) {
                    throw new Win32Exception(Marshal.GetLastWin32Error(), "Cannot verify running Launcher process " + id + ".");
                }
                try { using (WindowsIdentity identity = new WindowsIdentity(token)) { pinned.OwnerSid = identity.User.Value; } }
                finally { CloseHandle(token); }
                pinned.ProcessId = id; pinned.Path = path.ToString(); pinned.SessionId = session;
                pinned.CreationTimeUtc = DateTime.FromFileTimeUtc(created);
                return pinned;
            } catch { pinned.Dispose(); throw; }
        }
        List<IntPtr> MainWindows() {
            List<IntPtr> windows = new List<IntPtr>();
            if (!EnumWindows(delegate(IntPtr window, IntPtr argument) {
                int id; PipeNative.GetWindowThreadProcessId(window, out id);
                if (id == ProcessId) {
                    StringBuilder name = new StringBuilder(128); GetClassName(window, name, name.Capacity);
                    if (name.ToString() == "Launcher.DrawingPrototype.Window") windows.Add(window);
                }
                return true;
            }, IntPtr.Zero)) throw new Win32Exception(Marshal.GetLastWin32Error());
            if (windows.Count == 0 && WaitForSingleObject(handle, 0) != 0) {
                throw new InvalidOperationException("Launcher has no accessible main window; close it and try again.");
            }
            return windows;
        }
        public IntPtr MainWindow {
            get {
                if (WaitForSingleObject(handle, 0) == 0) throw new InvalidOperationException("The process has already exited.");
                List<IntPtr> windows = MainWindows();
                if (windows.Count != 1) throw new InvalidOperationException("The process does not have exactly one accessible main window.");
                return windows[0];
            }
        }
        public bool IsRunning { get { return WaitForSingleObject(handle, 0) == 0x102; } }
        // An elevated file worker can run under another logon. Keep it out
        // of the user's pipe. It only requests close on a reverified window.
        static bool Elevated() {
            using (WindowsIdentity identity = WindowsIdentity.GetCurrent()) {
                return new WindowsPrincipal(identity).IsInRole(WindowsBuiltInRole.Administrator);
            }
        }
        void RequestClose(IntPtr window, int remaining, Action<IntPtr, int, int> shutdown) {
            if (Elevated()) {
                IntPtr ignored;
                if (SendMessageTimeout(window, 0x10, IntPtr.Zero, IntPtr.Zero, 3, (uint)remaining, out ignored) == IntPtr.Zero)
                    throw new InvalidOperationException("Launcher did not accept a graceful close.");
            } else {
                shutdown(window, ProcessId, remaining);
            }
        }
        public void Close(int timeout, Action<IntPtr, int, int> shutdown) {
            if (WaitForSingleObject(handle, 0) == 0) return;
            List<IntPtr> windows = MainWindows();
            Stopwatch elapsed = Stopwatch.StartNew();
            foreach (IntPtr window in windows) {
                int id; PipeNative.GetWindowThreadProcessId(window, out id);
                if (id != ProcessId) continue;
                try { RequestClose(window, (int)Math.Max(1, timeout - elapsed.ElapsedMilliseconds), shutdown); }
                catch {
                    // The process may have exited between enumeration and the request.
                    if (WaitForSingleObject(handle, 0) != 0) throw;
                }
            }
            if (WaitForSingleObject(handle, (uint)Math.Max(0, timeout - elapsed.ElapsedMilliseconds)) != 0) {
                throw new InvalidOperationException("Launcher did not exit in time; close it and try again.");
            }
        }
        public void Dispose() { if (handle != IntPtr.Zero) { CloseHandle(handle); handle = IntPtr.Zero; } }
    }
}
'@
    $interop = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'WindowTextQuery.cs'))
    Add-Type -TypeDefinition ($definitions + [Environment]::NewLine + $interop)
}

function Get-LauncherProcessCandidates {
    Initialize-LauncherLifecycleNative
    [LauncherSetup.RunningProcess]::Candidates()
}

# TokenLogonSid is a TOKEN_GROUPS with one aligned SID_AND_ATTRIBUTES.
# WindowsIdentity.Groups omits the logon SID. A user SID would admit other logons.
function Get-LauncherPipeLogonSid {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $groups = [IntPtr]::Zero
    try {
        $tokenLogonSid = 28
        $size = 0
        [void][LauncherSetup.PipeNative]::GetTokenInformation($identity.Token, $tokenLogonSid, $groups, 0, [ref]$size)
        if ($size -le 0) { throw [ComponentModel.Win32Exception]::new() }
        $groups = [Runtime.InteropServices.Marshal]::AllocHGlobal($size)
        if (![LauncherSetup.PipeNative]::GetTokenInformation($identity.Token, $tokenLogonSid, $groups, $size, [ref]$size)) {
            throw [ComponentModel.Win32Exception]::new()
        }
        if ([Runtime.InteropServices.Marshal]::ReadInt32($groups) -ne 1) { throw 'Expected a single logon SID.' }
        $sid = [Runtime.InteropServices.Marshal]::ReadIntPtr($groups, [IntPtr]::Size)
        [Security.Principal.SecurityIdentifier]::new($sid).Value
    } finally {
        [Runtime.InteropServices.Marshal]::FreeHGlobal($groups)
        $identity.Dispose()
    }
}

# Match Pipewright. The .NET Framework constructor lacks PIPE_REJECT_REMOTE_CLIENTS.
function New-LauncherPipeServer([string]$Name) {
    $sddl = 'D:P(A;;GRGW;;;' + (Get-LauncherPipeLogonSid) + ')'
    $descriptor = [IntPtr]::Zero
    if (![LauncherSetup.PipeNative]::ConvertStringSecurityDescriptorToSecurityDescriptor($sddl, 1, [ref]$descriptor, [IntPtr]::Zero)) {
        throw [ComponentModel.Win32Exception]::new('Cannot restrict Launcher pipe access.')
    }
    try {
        $security = [LauncherSetup.SecurityAttributes]::new()
        $security.Length = [Runtime.InteropServices.Marshal]::SizeOf($security)
        $security.Descriptor = $descriptor
        $duplex = 3; $firstInstance = 0x80000; $overlapped = 0x40000000
        $messages = 4; $readMessages = 2; $rejectRemote = 8
        $handle = [LauncherSetup.PipeNative]::CreateNamedPipe($Name, ($duplex -bor $firstInstance -bor $overlapped),
            ($messages -bor $readMessages -bor $rejectRemote), 1, 16384, 16384, 0, [ref]$security)
        if ($handle.IsInvalid) { throw [ComponentModel.Win32Exception]::new('Cannot open the Launcher pipe.') }
    } finally {
        [void][LauncherSetup.PipeNative]::LocalFree($descriptor)
    }
    try {
        # The stream owns the handle after successful construction.
        [IO.Pipes.NamedPipeServerStream]::new([IO.Pipes.PipeDirection]::InOut, $true, $false, $handle)
    } catch { $handle.Dispose(); throw }
}

function Assert-LauncherPipeWindow([IntPtr]$Window, [int]$ProcessId) {
    $owner = 0
    if ($ProcessId -le 0 -or ![LauncherSetup.PipeNative]::GetWindowThreadProcessId($Window, [ref]$owner) -or $owner -ne $ProcessId) {
        throw 'Launcher window belongs to a different process than expected.'
    }
}

# One outstanding operation per stream. Even after cancellation we must join
# the operation before releasing its buffers. Completion can race the timeout.
function Complete-LauncherPipeOperation($Stream, [IAsyncResult]$Operation, [string]$EndMethod, [long]$Remaining) {
    if ($Operation.IsCompleted -or $Operation.AsyncWaitHandle.WaitOne([int][Math]::Max(0L, $Remaining))) {
        return $Stream.$EndMethod($Operation)
    }
    [void][LauncherSetup.PipeNative]::CancelIoEx($Stream.SafePipeHandle, [IntPtr]::Zero)
    try { [void]$Stream.$EndMethod($Operation) } catch [IO.IOException], [OperationCanceledException] {}
    throw [TimeoutException]::new('Launcher pipe request timed out.')
}

# Connect v2. All requests on one connection share the original deadline.
class LauncherInstancePipe : System.IDisposable {
    hidden static [Text.UTF8Encoding] $Utf8 = [Text.UTF8Encoding]::new($false, $true)
    hidden static [uint32] $Invitation
    # Three bytes per UTF-16 code unit cover even an all-BMP Windows path.
    hidden static [int] $RecordBytes = 3 * 32767 + 128
    hidden [IO.Pipes.NamedPipeServerStream] $Stream
    hidden [Diagnostics.Stopwatch] $Clock
    hidden [int] $Timeout

    LauncherInstancePipe([IO.Pipes.NamedPipeServerStream]$server, [Diagnostics.Stopwatch]$elapsed, [int]$limit) {
        $this.Stream = $server
        $this.Clock = $elapsed
        $this.Timeout = $limit
    }

    hidden [long] Remaining() {
        return $this.Timeout - $this.Clock.ElapsedMilliseconds
    }

    hidden [string] Exchange([string]$command, [string]$header, [int]$capacity) {
        if ($this.Remaining() -le 0) { throw [TimeoutException]::new('Launcher pipe request timed out.') }
        $request = [LauncherInstancePipe]::Utf8.GetBytes($command)
        $write = $this.Stream.BeginWrite($request, 0, $request.Length, $null, $null)
        Complete-LauncherPipeOperation $this.Stream $write EndWrite $this.Remaining()
        $bytes = [byte[]]::new($capacity)
        $read = $this.Stream.BeginRead($bytes, 0, $bytes.Length, $null, $null)
        $count = Complete-LauncherPipeOperation $this.Stream $read EndRead $this.Remaining()
        if (!$count -or !$this.Stream.IsMessageComplete) { throw 'Incomplete or oversized Launcher reply.' }
        try { $reply = [LauncherInstancePipe]::Utf8.GetString($bytes, 0, $count) }
        catch [Text.DecoderFallbackException] { throw 'Invalid UTF-8 in Launcher reply.' }
        if (!$reply.StartsWith($header, [StringComparison]::Ordinal) -or $reply.IndexOf([char]0) -ge 0) {
            throw 'Unexpected Launcher reply.'
        }
        return $reply.Substring($header.Length)
    }

    [string] ReadRestartArguments() {
        $text = $this.Exchange('get-restart-arguments', "restart-arguments`narguments: ", [LauncherInstancePipe]::RecordBytes)
        if ($text.Length -gt 32766) { throw 'Restart arguments too long.' }
        return $text
    }

    [object] ReadProfile() {
        $reply = $this.Exchange('get-profile', "profile`nrecovered: ", [LauncherInstancePipe]::RecordBytes)
        $source = "`nsource: "
        $field = $reply.IndexOf($source, [StringComparison]::Ordinal)
        if ($field -lt 0) { throw 'Missing profile source.' }
        $state = $reply.Substring(0, $field)
        $path = $reply.Substring($field + $source.Length)
        if ((!$state.Equals('yes') -and !$state.Equals('no')) -or !$path.Length -or $path.Length -gt 32767 -or
            $path.Contains("`r") -or $path.Contains("`n")) { throw 'Invalid profile.' }
        return [pscustomobject]@{ Path = $path; Recovered = $state.Equals('yes') }
    }

    hidden [void] Control([string]$command, [string]$expected) {
        if ($this.Exchange($command, $expected, 64).Length) { throw "Invalid $command reply." }
    }

    [void] Reveal() { $this.Control('reveal', 'revealing') }
    [void] Close() {
        try { $this.Control('close', 'closed') } finally { $this.Dispose() }
    }
    [void] Shutdown() {
        try { $this.Control('shutdown', 'closing') } finally { $this.Dispose() }
    }
    [void] Dispose() { $this.Stream.Dispose() }
}

<#
.SYNOPSIS
Invites a pinned Launcher to a private duplex pipe and verifies the peer.
.DESCRIPTION
Keep the target process pinned throughout the conversation. Issue one
command at a time and dispose the returned connection in a finally block.
#>
function Open-LauncherInstancePipe([IntPtr]$Window, [int]$ProcessId, [int]$TimeoutMs = 5000) {
    if ($TimeoutMs -lt 1 -or $TimeoutMs -gt 30000) { throw 'Expected 1 through 30000 milliseconds.' }
    Initialize-LauncherLifecycleNative
    $clock = [Diagnostics.Stopwatch]::StartNew()
    Assert-LauncherPipeWindow $Window $ProcessId
    if (![LauncherInstancePipe]::Invitation) {
        [LauncherInstancePipe]::Invitation = [LauncherSetup.PipeNative]::RegisterWindowMessage('Dlugosz.Launcher.Connect.v2')
        if (![LauncherInstancePipe]::Invitation) { throw [ComponentModel.Win32Exception]::new() }
    }
    do { $serial = [LauncherSetup.PipeNative]::NextSerial() } while (!$serial)
    $server = New-LauncherPipeServer "\\.\pipe\Launcher-$PID-$ProcessId-$serial"
    try {
        $caller = [UIntPtr]::new([uint32]$PID)
        $word = [IntPtr]::new([long]$serial)
        if (![LauncherSetup.PipeNative]::PostMessage($Window, [LauncherInstancePipe]::Invitation, $caller, $word)) {
            throw [ComponentModel.Win32Exception]::new('Cannot invite the running Launcher.')
        }
        $wait = $server.BeginWaitForConnection($null, $null)
        Complete-LauncherPipeOperation $server $wait EndWaitForConnection ($TimeoutMs - $clock.ElapsedMilliseconds)
        $peer = 0
        if (![LauncherSetup.PipeNative]::GetNamedPipeClientProcessId($server.SafePipeHandle, [ref]$peer) -or $peer -ne $ProcessId) {
            throw 'Unexpected Launcher pipe client.'
        }
        Assert-LauncherPipeWindow $Window $ProcessId
        $server.ReadMode = [IO.Pipes.PipeTransmissionMode]::Message
        return [LauncherInstancePipe]::new($server, $clock, $TimeoutMs)
    } catch { $server.Dispose(); throw }
}
