using AxMSTSCLib;
using MSTSCLib;

Console.WriteLine(typeof(IMsRdpClient).Assembly.FullName);
Console.WriteLine(typeof(AxMsRdpClient9NotSafeForScripting).Assembly.FullName);

if (Directory.EnumerateFiles(AppContext.BaseDirectory, "ironrdpax.dll", SearchOption.AllDirectories).Any())
    throw new InvalidOperationException("ironrdpax.dll was deployed without MsRdpExIronRdpAx=true.");
