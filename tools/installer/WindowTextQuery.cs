// Launcher (support tools) - tools/installer/WindowTextQuery.cs
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

// Setup and the Updater maintenance manifest use this filename. Keep the
// client usable from Windows PowerShell 5.1 and PowerShell 7.
namespace LauncherSetup {
    using System;
    using System.ComponentModel;
    using System.Diagnostics;
    using System.Globalization;
    using System.IO;
    using System.IO.Pipes;
    using System.Runtime.InteropServices;
    using System.Security.Principal;
    using System.Text;
    using System.Threading;
    using Microsoft.Win32.SafeHandles;

    public sealed class InstanceProfile {
        public string Path { get; internal set; }
        public bool Recovered { get; internal set; }
    }

    // The caller pins the process throughout discovery, query and shutdown.
    // Issue requests sequentially. The deadline covers the whole conversation.
    public sealed class InstancePipe : IDisposable {
        // Three bytes per Windows UTF-16 unit cover even an all-BMP path.
        const int RecordBytes = 3 * 32767 + 128;
        const int ControlBytes = 64;
        static readonly Encoding Utf8 = new UTF8Encoding(false, true);
        static int sequence;
        readonly Stopwatch elapsed = Stopwatch.StartNew();
        readonly int timeout;
        readonly NamedPipeServerStream pipe;
        readonly SafePipeHandle handle;

        public InstancePipe(IntPtr window, int processId, int timeoutMs) {
            if (timeoutMs < 1 || timeoutMs > 30000)
                throw new ArgumentOutOfRangeException("timeoutMs", "Expected 1 through 30000 milliseconds.");
            timeout = timeoutMs;
            CheckWindow(window, processId);
            int controller = GetCurrentProcessId();
            uint serial = unchecked((uint)Interlocked.Increment(ref sequence));
            if (serial == 0) serial = unchecked((uint)Interlocked.Increment(ref sequence));
            string name = String.Format(CultureInfo.InvariantCulture, @"\\.\pipe\Launcher-{0}-{1}-{2}",
                                        controller, processId, serial);
            handle = Listen(name);
            try {
                pipe = new NamedPipeServerStream(PipeDirection.InOut, true, false, handle);
                uint message = RegisterWindowMessage("Dlugosz.Launcher.Connect.v2");
                if (message == 0 || !PostMessage(window, message, new IntPtr(controller), new IntPtr(unchecked((int)serial))))
                    throw new Win32Exception(Marshal.GetLastWin32Error(), "Cannot invite the running Launcher.");
                Complete(pipe.BeginWaitForConnection(null, null), pipe.EndWaitForConnection);
                int peer;
                if (!GetNamedPipeClientProcessId(handle, out peer) || peer != processId)
                    throw new InvalidDataException("Unexpected Launcher pipe client.");
                CheckWindow(window, processId);
                pipe.ReadMode = PipeTransmissionMode.Message;
            } catch {
                Dispose();
                throw;
            }
        }

        public string ReadRestartArguments() {
            string arguments = Exchange("get-restart-arguments", "restart-arguments\narguments: ");
            if (arguments.Length > 32766) throw new InvalidDataException("Restart arguments too long.");
            return arguments;
        }

        public InstanceProfile ReadProfile() {
            string reply = Exchange("get-profile", "profile\nrecovered: ");
            const string source = "\nsource: ";
            int field = reply.IndexOf(source, StringComparison.Ordinal);
            if (field < 0) throw new InvalidDataException("Missing profile source.");
            string state = reply.Substring(0, field), path = reply.Substring(field + source.Length);
            if ((state != "yes" && state != "no") || path.Length == 0 || path.Length > 32767 ||
                    path.Contains("\r") || path.Contains("\n")) throw new InvalidDataException("Invalid profile.");
            return new InstanceProfile { Path = path, Recovered = state == "yes" };
        }

        public void Reveal() {
            if (Exchange("reveal", "revealing", ControlBytes).Length != 0)
                throw new InvalidDataException("Invalid reveal reply.");
        }

        public void Close() {
            try {
                if (Exchange("close", "closed", ControlBytes).Length != 0)
                    throw new InvalidDataException("Invalid close reply.");
            } finally { Dispose(); }
        }

        public void Shutdown() {
            if (Exchange("shutdown", "closing", ControlBytes).Length != 0)
                throw new InvalidDataException("Invalid shutdown reply.");
        }

        string Exchange(string command, string header, int capacity = RecordBytes) {
            if (elapsed.ElapsedMilliseconds >= timeout) throw Expired();
            byte[] request = Utf8.GetBytes(command);
            Complete(pipe.BeginWrite(request, 0, request.Length, null, null), pipe.EndWrite);
            byte[] bytes = new byte[capacity];
            int count = 0;
            Complete(pipe.BeginRead(bytes, 0, bytes.Length, null, null), delegate(IAsyncResult op) { count = pipe.EndRead(op); });
            if (count == 0 || !pipe.IsMessageComplete)
                throw new InvalidDataException("Incomplete or oversized Launcher reply.");
            string reply;
            try { reply = Utf8.GetString(bytes, 0, count); }
            catch (DecoderFallbackException error) {
                throw new InvalidDataException("Invalid UTF-8 in Launcher reply.", error);
            }
            if (!reply.StartsWith(header, StringComparison.Ordinal) || reply.IndexOf('\0') >= 0)
                throw new InvalidDataException("Unexpected Launcher reply.");
            return reply.Substring(header.Length);
        }

        static TimeoutException Expired() { return new TimeoutException("Launcher pipe request timed out."); }

        void Complete(IAsyncResult operation, Action<IAsyncResult> end) {
            int remaining = (int)Math.Max(0, timeout - elapsed.ElapsedMilliseconds);
            if (operation.IsCompleted || operation.AsyncWaitHandle.WaitOne(remaining)) {
                end(operation);
                return;
            }
            // Just one outstanding operation. Drain it even when completion
            // races cancellation, before disposing the pipe and its buffers.
            CancelIoEx(handle, IntPtr.Zero);
            try { end(operation); } catch (IOException) {} catch (OperationCanceledException) {}
            throw Expired();
        }

        public void Dispose() {
            if (pipe != null) pipe.Dispose();
            else handle.Dispose();
        }

        static void CheckWindow(IntPtr window, int expected) {
            int actual;
            if (expected <= 0 || GetWindowThreadProcessId(window, out actual) == 0 || actual != expected)
                throw new InvalidOperationException("Launcher window belongs to a different process than expected.");
        }

        [DllImport("advapi32.dll", SetLastError=true)]
        static extern bool GetTokenInformation(IntPtr token, int info, IntPtr groups, int capacity, out int size);

        static string LogonSid() {
            // WindowsIdentity.Groups omits the logon SID. TokenLogonSid returns
            // a TOKEN_GROUPS containing exactly one aligned SID_AND_ATTRIBUTES.
            const int TokenLogonSid = 28;
            using (WindowsIdentity identity = WindowsIdentity.GetCurrent()) {
                int size;
                GetTokenInformation(identity.Token, TokenLogonSid, IntPtr.Zero, 0, out size);
                if (size <= 0) throw new Win32Exception(Marshal.GetLastWin32Error());
                IntPtr groups = Marshal.AllocHGlobal(size);
                try {
                    if (!GetTokenInformation(identity.Token, TokenLogonSid, groups, size, out size))
                        throw new Win32Exception(Marshal.GetLastWin32Error());
                    if (Marshal.ReadInt32(groups) != 1) throw new InvalidOperationException("Expected a single logon SID.");
                    return new SecurityIdentifier(Marshal.ReadIntPtr(groups, IntPtr.Size)).Value;
                } finally { Marshal.FreeHGlobal(groups); }
            }
        }

        // Create the first local instance with the same logon ACL as Pipewright.
        // The older .NET Framework pipe constructor lacks the local-only flag.
        static SafePipeHandle Listen(string name) {
            const uint Duplex = 3, FirstInstance = 0x80000, Overlapped = 0x40000000;
            const uint Messages = 4, ReadMessages = 2, RejectRemote = 8;
            SecurityAttributes security = new SecurityAttributes();
            security.Length = Marshal.SizeOf(security);
            if (!ConvertStringSecurityDescriptorToSecurityDescriptor("D:P(A;;GRGW;;;" + LogonSid() + ")",
                    1, out security.Descriptor, IntPtr.Zero))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "Cannot restrict Launcher pipe access.");
            try {
                SafePipeHandle result = CreateNamedPipe(name, Duplex | FirstInstance | Overlapped,
                    Messages | ReadMessages | RejectRemote, 1, 16384, 16384, 0, ref security);
                if (result.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error(), "Cannot open the Launcher pipe.");
                return result;
            } finally { LocalFree(security.Descriptor); }
        }

        [StructLayout(LayoutKind.Sequential)]
        struct SecurityAttributes { public int Length; public IntPtr Descriptor; public int Inherit; }
        [DllImport("kernel32.dll")] static extern int GetCurrentProcessId();
        [DllImport("kernel32.dll")] static extern IntPtr LocalFree(IntPtr pointer);
        [DllImport("kernel32.dll")] static extern bool CancelIoEx(SafePipeHandle pipe, IntPtr operation);
        [DllImport("kernel32.dll")] static extern bool GetNamedPipeClientProcessId(SafePipeHandle pipe, out int pid);
        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        static extern SafePipeHandle CreateNamedPipe(string name, uint access, uint mode, int instances,
            int output, int input, int timeout, ref SecurityAttributes security);
        [DllImport("advapi32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        static extern bool ConvertStringSecurityDescriptorToSecurityDescriptor(string sddl, uint revision,
            out IntPtr descriptor, IntPtr size);
        [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        static extern uint RegisterWindowMessage(string name);
        [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        static extern bool PostMessage(IntPtr window, uint message, IntPtr word, IntPtr data);
        [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out int pid);
    }
}
