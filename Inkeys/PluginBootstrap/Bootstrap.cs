// Inkeys 托管插件的引导程序集：宿主启动 .NET 10 运行时之后第一个调用它。
// 只做一件事：设置全进程的未处理异常处理器，把插件自建线程、线程池上的未处理异常归因到插件并通知宿主。
// 插件本身由宿主直接经 load_assembly_and_get_function_pointer 加载（每个插件一个独立的加载上下文），不经过这里。
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.ExceptionServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using System.Threading;

namespace Inkeys.PluginBootstrap;

public static unsafe class Bootstrap
{
	private const int S_OK = 0;
	private const int S_FALSE = 1;
	private const int E_POINTER = unchecked((int)0x80004003);
	private const int E_FAIL = unchecked((int)0x80004005);
	private const int MaxDescriptionLength = 200;
	private const int MaxExceptionDepth = 8;

	// 宿主的故障回调：int __stdcall (const wchar_t* assemblyPath, const wchar_t* description)。
	// 返回非 0 表示宿主认出了这个程序集所属的插件，并已把它隔离。
	private static delegate* unmanaged[Stdcall]<char*, char*, int> report;
	private static int initialized;

	/// <summary>
	/// 宿主调用的入口：int __stdcall Initialize(void* reportFault)。全进程只生效一次，重复调用返回 S_FALSE。
	/// </summary>
	[UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvStdcall) })]
	public static int Initialize(nint reportFault)
	{
		try
		{
			if (reportFault == 0)
				return E_POINTER;
			if (Interlocked.Exchange(ref initialized, 1) != 0)
				return S_FALSE;
			report = (delegate* unmanaged[Stdcall]<char*, char*, int>)reportFault;
			// 全进程只能设一次（.NET 10 起）。由宿主的引导程序集持有，插件无法再设。
			ExceptionHandling.SetUnhandledExceptionHandler(HandleUnhandled);
			return S_OK;
		}
		catch (Exception exception)
		{
			return exception.HResult < 0 ? exception.HResult : E_FAIL;
		}
	}

	// 返回 true：异常已归因到某个插件、该插件已被宿主隔离，进程继续运行（自建线程照常结束，线程池继续工作）。
	// 返回 false：归因不到任何插件，按 .NET 的默认行为结束进程。
	private static bool HandleUnhandled(Exception exception)
	{
		try
		{
			// 先按堆栈归因：这一步不执行插件的代码。归因不到就不必再取说明。
			List<AssemblyLoadContext> contexts = PluginContexts(exception);
			if (contexts.Count == 0)
				return false;
			// 异常说明在归因之后才取：Message 可以被插件重写，读取失败时用固定文本，不影响归因。
			string description = Describe(exception);
			foreach (AssemblyLoadContext context in contexts)
			{
				// 宿主按插件主程序集的完整路径认插件：把这个加载上下文里的程序集逐个交给宿主，认出一个即止。
				foreach (Assembly assembly in context.Assemblies)
				{
					if (assembly.IsDynamic)
						continue;
					string location = assembly.Location;
					if (string.IsNullOrEmpty(location))
						continue;
					if (Report(location, description))
						return true;
				}
			}
		}
		catch
		{
			// 处理器里不能再抛出异常：归因失败按“归因不到”处理。
		}
		return false;
	}

	private static bool Report(string location, string description)
	{
		fixed (char* path = location)
		fixed (char* text = description)
		{
			return report(path, text) != 0;
		}
	}

	// 异常抛出路径上各帧所属的、不是默认上下文的加载上下文，按出现顺序去重。
	// 插件由宿主各自放在独立的加载上下文里；框架程序集与本引导程序集都在默认上下文，自然被跳过。
	private static List<AssemblyLoadContext> PluginContexts(Exception exception)
	{
		var contexts = new List<AssemblyLoadContext>();
		Exception? current = exception;
		for (int depth = 0; current is not null && depth < MaxExceptionDepth; depth++, current = current.InnerException)
		{
			StackFrame[] frames = new StackTrace(current, false).GetFrames();
			foreach (StackFrame frame in frames)
			{
				MethodBase? method = frame.GetMethod();
				Assembly? assembly = method?.DeclaringType?.Assembly ?? method?.Module.Assembly;
				if (assembly is null)
					continue;
				AssemblyLoadContext? context = AssemblyLoadContext.GetLoadContext(assembly);
				if (context is null || context == AssemblyLoadContext.Default || contexts.Contains(context))
					continue;
				contexts.Add(context);
			}
		}
		return contexts;
	}

	private static string Describe(Exception exception)
	{
		string typeName = exception.GetType().FullName ?? "System.Exception";
		string text;
		try
		{
			text = typeName + ": " + exception.Message;
		}
		catch
		{
			text = typeName + " (message unavailable)";
		}
		var builder = new System.Text.StringBuilder(Math.Min(text.Length, MaxDescriptionLength));
		foreach (char c in text)
		{
			if (builder.Length >= MaxDescriptionLength)
				break;
			builder.Append(char.IsControl(c) ? ' ' : c);
		}
		return builder.ToString();
	}
}
