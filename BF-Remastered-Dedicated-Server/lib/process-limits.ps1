$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Runtime.InteropServices;

public static class BfJobLimit {
  [StructLayout(LayoutKind.Sequential)]
  struct JOBOBJECT_BASIC_LIMIT_INFORMATION {
    public long PerProcessUserTimeLimit;
    public long PerJobUserTimeLimit;
    public uint LimitFlags;
    public UIntPtr MinimumWorkingSetSize;
    public UIntPtr MaximumWorkingSetSize;
    public uint ActiveProcessLimit;
    public UIntPtr Affinity;
    public uint PriorityClass;
    public uint SchedulingClass;
  }
  [StructLayout(LayoutKind.Sequential)]
  struct IO_COUNTERS {
    public ulong ReadOperationCount;
    public ulong WriteOperationCount;
    public ulong OtherOperationCount;
    public ulong ReadTransferCount;
    public ulong WriteTransferCount;
    public ulong OtherTransferCount;
  }
  [StructLayout(LayoutKind.Sequential)]
  struct JOBOBJECT_EXTENDED_LIMIT_INFORMATION {
    public JOBOBJECT_BASIC_LIMIT_INFORMATION BasicLimitInformation;
    public IO_COUNTERS IoInfo;
    public UIntPtr ProcessMemoryLimit;
    public UIntPtr JobMemoryLimit;
    public UIntPtr PeakProcessMemoryUsed;
    public UIntPtr PeakJobMemoryUsed;
  }
  [DllImport("kernel32.dll", SetLastError = true)]
  static extern IntPtr CreateJobObject(IntPtr lpJobAttributes, string lpName);
  [DllImport("kernel32.dll", SetLastError = true)]
  static extern bool SetInformationJobObject(IntPtr hJob, int infoClass, ref JOBOBJECT_EXTENDED_LIMIT_INFORMATION info, uint length);
  [DllImport("kernel32.dll", SetLastError = true)]
  static extern bool AssignProcessToJobObject(IntPtr hJob, IntPtr hProcess);
  [DllImport("kernel32.dll", SetLastError = true)]
  static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
  [DllImport("kernel32.dll", SetLastError = true)]
  static extern bool CloseHandle(IntPtr h);
  [DllImport("kernel32.dll", SetLastError = true)]
  static extern bool SetProcessAffinityMask(IntPtr hProcess, UIntPtr mask);
  static readonly List<IntPtr> jobs = new List<IntPtr>();
  public static string Apply(int pid, ulong memoryBytes, ulong mask) {
    IntPtr hProc = OpenProcess(0x001F0FFF, false, pid);
    if (hProc == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error(), "OpenProcess failed");
    IntPtr job = IntPtr.Zero;
    try {
      job = CreateJobObject(IntPtr.Zero, null);
      if (job == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error(), "CreateJobObject failed");
      var info = new JOBOBJECT_EXTENDED_LIMIT_INFORMATION();
      uint flags = 0;
      if (memoryBytes > 0) {
        flags |= 0x00000100;
        info.BasicLimitInformation.LimitFlags |= 0x00000200;
        info.ProcessMemoryLimit = new UIntPtr(memoryBytes);
        info.JobMemoryLimit = new UIntPtr(memoryBytes);
      }
      if (mask != 0) {
        flags |= 0x00000010;
        info.BasicLimitInformation.Affinity = new UIntPtr(mask);
      }
      info.BasicLimitInformation.LimitFlags |= flags;
      if (!SetInformationJobObject(job, 9, ref info, (uint)Marshal.SizeOf(typeof(JOBOBJECT_EXTENDED_LIMIT_INFORMATION))))
        throw new Win32Exception(Marshal.GetLastWin32Error(), "SetInformationJobObject failed");
      if (!AssignProcessToJobObject(job, hProc))
        throw new Win32Exception(Marshal.GetLastWin32Error(), "AssignProcessToJobObject failed");
      if (mask != 0) SetProcessAffinityMask(hProc, new UIntPtr(mask));
      jobs.Add(job);
      job = IntPtr.Zero;
      return "OK";
    } finally {
      if (job != IntPtr.Zero) CloseHandle(job);
      CloseHandle(hProc);
    }
  }
}
"@
[Console]::Out.WriteLine('READY')
[Console]::Out.Flush()
while ($true) {
  $line = [Console]::In.ReadLine()
  if ($line -eq $null) { break }
  $line = $line.Trim()
  if (-not $line) { continue }
  if ($line -eq 'QUIT') { break }
  try {
    $p = $line.Split(' ')
    if ($p.Length -ne 4 -or $p[0] -ne 'APPLY') { throw 'bad command' }
    $procId = [int]$p[1]
    $mb = [int]$p[2]
    $mask = [Convert]::ToUInt64($p[3])
    $memBytes = [uint64]$mb * 1048576
    $r = [BfJobLimit]::Apply($procId, $memBytes, $mask)
    [Console]::Out.WriteLine($r)
  } catch {
    [Console]::Out.WriteLine('ERR ' + $_.Exception.Message.Replace("`r", ' ').Replace("`n", ' '))
  }
  [Console]::Out.Flush()
}
