// Launcher (support tools) - tools/installer/WindowTextQuery.cs
// <github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt.

// Setup and Updater verify this installed filename. Processes.ps1 implements
// the conversation. Keep the native declarations compatible with PowerShell 5.1.
namespace LauncherSetup {
    using System;
    using System.Runtime.InteropServices;
    using Microsoft.Win32.SafeHandles;

    [StructLayout(LayoutKind.Sequential)]
    public struct SecurityAttributes {
        public int Length;
        public IntPtr Descriptor;
        public int Inherit;
    }

    public static class PipeNative {
        [DllImport("user32.dll")]
        public static extern uint GetWindowThreadProcessId(IntPtr window, out int pid);

        [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        public static extern uint RegisterWindowMessage(string name);

        [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        public static extern bool PostMessage(IntPtr window, uint message, UIntPtr word, IntPtr data);

        [DllImport("advapi32.dll", SetLastError=true)]
        public static extern bool GetTokenInformation(IntPtr token, int info, IntPtr groups, int capacity, out int size);

        [DllImport("advapi32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        public static extern bool ConvertStringSecurityDescriptorToSecurityDescriptor(string sddl, uint revision,
            out IntPtr descriptor, IntPtr size);

        [DllImport("kernel32.dll")]
        public static extern IntPtr LocalFree(IntPtr pointer);

        [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
        public static extern SafePipeHandle CreateNamedPipe(string name, uint access, uint mode, int instances,
            int output, int input, int timeout, ref SecurityAttributes security);

        [DllImport("kernel32.dll")]
        public static extern bool GetNamedPipeClientProcessId(SafePipeHandle pipe, out int pid);

        [DllImport("kernel32.dll")]
        public static extern bool CancelIoEx(SafePipeHandle pipe, IntPtr operation);

        // Interlocked needs a reference to the actual shared field across runspaces.
        static int sequence;
        public static uint NextSerial() {
            return unchecked((uint)System.Threading.Interlocked.Increment(ref sequence));
        }
    }
}
