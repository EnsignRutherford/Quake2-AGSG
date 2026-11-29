/*
 * Copyright (C) 2011 Yamagi Burmeister
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * This is a signal handler for printing some hints to debug problem in
 * the case of a crash. On Linux a backtrace is printed. Additionally
 * a special handler for SIGINT and SIGTERM is supplied.
 *
 * =======================================================================
 */

#if defined(__linux__) && defined(__arm__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define YQ2_CRASH_REGISTERS
#endif

#include <signal.h>
#include <string.h>
#ifdef YQ2_CRASH_REGISTERS
#include <ucontext.h>
#endif

#include "../../common/header/common.h"

#ifdef YQ2_CRASH_REGISTERS
/* Prints the fault address, the ARM registers and the memory map so the
   crash location can be resolved offline (addr2line on pc - map base). */
static void
printRegisters(siginfo_t *info, void *context)
{
	ucontext_t *uc = (ucontext_t *)context;
	FILE *maps;
	char line[256];

	if (info != NULL)
	{
		printf("Fault addr:   %p (si_code %i)\n", info->si_addr, info->si_code);
	}

	if (uc != NULL)
	{
		printf("pc=%08lx lr=%08lx sp=%08lx fp=%08lx\n",
				(unsigned long)uc->uc_mcontext.arm_pc,
				(unsigned long)uc->uc_mcontext.arm_lr,
				(unsigned long)uc->uc_mcontext.arm_sp,
				(unsigned long)uc->uc_mcontext.arm_fp);
		printf("r0=%08lx r1=%08lx r2=%08lx r3=%08lx r4=%08lx r5=%08lx\n",
				(unsigned long)uc->uc_mcontext.arm_r0,
				(unsigned long)uc->uc_mcontext.arm_r1,
				(unsigned long)uc->uc_mcontext.arm_r2,
				(unsigned long)uc->uc_mcontext.arm_r3,
				(unsigned long)uc->uc_mcontext.arm_r4,
				(unsigned long)uc->uc_mcontext.arm_r5);
		printf("r6=%08lx r7=%08lx r8=%08lx r9=%08lx r10=%08lx ip=%08lx\n\n",
				(unsigned long)uc->uc_mcontext.arm_r6,
				(unsigned long)uc->uc_mcontext.arm_r7,
				(unsigned long)uc->uc_mcontext.arm_r8,
				(unsigned long)uc->uc_mcontext.arm_r9,
				(unsigned long)uc->uc_mcontext.arm_r10,
				(unsigned long)uc->uc_mcontext.arm_ip);
	}

	maps = fopen("/proc/self/maps", "r");

	if (maps != NULL)
	{
		printf("Memory map:\n");

		while (fgets(line, sizeof(line), maps) != NULL)
		{
			printf("  %s", line);
		}

		printf("\n");
		fclose(maps);
	}
}
#endif

#if defined(HAVE_EXECINFO)
#include <execinfo.h>

static void
printBacktrace(int sig)
{
	void *array[15];
	size_t size;
	char **strings;
	int i;

	size = backtrace(array, 15);
	strings = backtrace_symbols(array, size);

	printf("Product:      Yamagi Quake II\n");
	printf("Version:      %s\n", YQ2VERSION);
	printf("Platform:     %s\n", YQ2OSTYPE);
	printf("Architecture: %s\n", YQ2ARCH);
	printf("Compiler:     %s\n", __VERSION__);
	printf("Signal:       %i\n", sig);
	printf("\nBacktrace:\n");

	for (i = 0; i < size; i++)
	{
		printf("  %s\n", strings[i]);
	}

	printf("\n");
}

#else

static void
printBacktrace(int sig)
{
	printf("Product:      Yamagi Quake II\n");
	printf("Version:      %s\n", YQ2VERSION);
	printf("Platform:     %s\n", YQ2OSTYPE);
	printf("Architecture: %s\n", YQ2ARCH);
	printf("Compiler:     %s\n", __VERSION__);
	printf("Signal:       %i\n", sig);
	printf("\nBacktrace:\n");
	printf("  Not available on this platform.\n\n");
}

#endif

#ifdef YQ2_CRASH_REGISTERS
static void
signalhandler(int sig, siginfo_t *info, void *context)
#else
static void
signalhandler(int sig)
#endif
{
	printf("\n=======================================================\n");
	printf("\nYamagi Quake II crashed! This should not happen...\n");
	printf("\nMake sure that you're using the last version. It can\n");
	printf("be found at http://www.yamagi.org/quake2. If you do,\n");
	printf("send a bug report to quake2@yamagi.org and include:\n\n");
	printf(" - This output\n");
	printf(" - The conditions that triggered the crash\n");
	printf(" - How to reproduce the crash (if known)\n");
	printf(" - The following files. None of them contains private\n");
	printf("   data. They're necessary to analyze the backtrace:\n\n");
	printf("    - quake2 (the executable / binary)\n\n");
	printf("    - game.so (the game.so of the mod you were playing\n");
	printf("      when the game crashed. baseq2/game.so for the\n");
	printf("      main game)\n\n");
	printf(" - Any other data which you think might be useful\n");
	printf("\nThank you very much for your help, making Yamagi Quake\n");
	printf("II an even better source port. It's much appreciated.\n");
	printf("\n=======================================================\n\n");

	printBacktrace(sig);

#ifdef YQ2_CRASH_REGISTERS
	printRegisters(info, context);
#endif

	/* make sure this is written */
	fflush(stdout);

	/* reset signalhandler */
	signal(SIGSEGV, SIG_DFL);
	signal(SIGILL, SIG_DFL);
	signal(SIGFPE, SIG_DFL);
	signal(SIGABRT, SIG_DFL);
	signal(SIGBUS, SIG_DFL);

	/* pass signal to the os */
	raise(sig);
}

extern qboolean quitnextframe;

static void
terminate(int sig)
{
	quitnextframe = true;
}

void
registerHandler(void)
{
	/* Crash */
#ifdef YQ2_CRASH_REGISTERS
	struct sigaction action;
	const int crashsignals[] = {SIGSEGV, SIGILL, SIGFPE, SIGABRT, SIGBUS};

	memset(&action, 0, sizeof(action));
	sigemptyset(&action.sa_mask);
	action.sa_sigaction = signalhandler;
	action.sa_flags = SA_SIGINFO;

	for (size_t i = 0; i < sizeof(crashsignals) / sizeof(crashsignals[0]); i++)
	{
		sigaction(crashsignals[i], &action, NULL);
	}
#else
	signal(SIGSEGV, signalhandler);
	signal(SIGILL, signalhandler);
	signal(SIGFPE, signalhandler);
	signal(SIGABRT, signalhandler);
	signal(SIGBUS, signalhandler);
#endif

	/* User abort */
	signal(SIGINT, terminate);
	signal(SIGTERM, terminate);
}
