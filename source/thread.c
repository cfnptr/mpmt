// Copyright 2020-2027 Nikita Fediuchin. All rights reserved.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "mpmt/thread.h"
#include "mpmt/atomic.h"

#if __linux__ || __APPLE__
#include <sched.h>
#include <errno.h>
#include <pthread.h>
#elif _WIN32
#include <windows.h>
#else
#error Unknown operating system
#endif

#include <stdlib.h>
#include <string.h>
#include <assert.h>

#if __linux__ || __APPLE__
#define THREAD pthread_t
#elif _WIN32
#define THREAD HANDLE
#else
#error Unknown operating system
#endif

struct Thread_T
{
	THREAD handle;
	atomic_int8 joined;
};
typedef struct ThreadData_T
{
	void (*function)(void*);
	void* argument;
} ThreadData;

#if __linux__ || __APPLE__
static void* threadFunction(void* argument)
#elif _WIN32
static DWORD WINAPI threadFunction(LPVOID argument)
#endif
{
	ThreadData* threadData = (ThreadData*)argument;
	threadData->function(threadData->argument);
	free(threadData);
	return 0;
}

//**********************************************************************************************************************
Thread createThread(void(*function)(void*), void* argument)
{
	assert(function);

	Thread thread = malloc(sizeof(Thread_T));
	if(!thread) return NULL;
	thread->joined = 0;

	ThreadData* threadData = malloc(sizeof(ThreadData));
	if(!threadData)
	{
		free(thread);
		return NULL;
	}
	threadData->function = function;
	threadData->argument = argument;
	
	#if __linux__ || __APPLE__
	int result = pthread_create(&thread->handle, NULL, threadFunction, threadData);
	if (result != 0)
	{
		free(threadData); free(thread);
		return NULL;
	}
	#elif _WIN32
	thread->handle = CreateThread(NULL, 0, threadFunction, threadData, 0, NULL);
	if (thread->handle == NULL)
	{
		free(threadData); free(thread);
		return NULL;
	}
	#endif
	return thread;
}
void destroyThread(Thread thread)
{
	if (!thread)
		return;

	if (!atomicLoad8(&thread->joined))
	{
		#if __linux__ || __APPLE__
		if (pthread_detach(thread->handle) != 0) abort();
		#elif _WIN32
		if (CloseHandle(thread->handle) != TRUE) abort();
		#endif
	}

	free(thread);
}

void joinThread(Thread thread)
{
	assert(thread);
	if (atomicLoad8(&thread->joined)) abort();
	atomicStore8(&thread->joined, 1);

	#if __linux__ || __APPLE__
	if (pthread_join(thread->handle, NULL) != 0) abort();
	#elif _WIN32
	THREAD handle = thread->handle;
	if (WaitForSingleObject(handle, INFINITE) != WAIT_OBJECT_0) abort();
	if (CloseHandle(handle) != TRUE) abort();
	#endif
}
void sleepThread(double delay)
{
	assert(delay >= 0.0);

	#if __linux__ || __APPLE__
	struct timespec spec;
	spec.tv_sec = (time_t)delay;
	spec.tv_nsec = (long)((delay - (double)spec.tv_sec) * 1e9);

	while (true)
	{
		if (nanosleep(&spec, &spec) != 0)
		{
			int error = errno;
			if (error == EINTR)
				continue; // Note: resuming sleep.
			else abort();
		}

		return;
	}
	#elif _WIN32
	Sleep((DWORD)(delay * 1000.0));
	#endif
}
bool yieldThread()
{
	#if __linux__ || __APPLE__
	return sched_yield() == 0;
	#elif _WIN32
	return SwitchToThread() == TRUE;
	#endif
}

//**********************************************************************************************************************
bool isThreadJoined(Thread thread)
{
	assert(thread);
	return atomicLoad8(&thread->joined);
}
bool isThreadCurrent(Thread thread)
{
	assert(thread);
	if (atomicLoad8(&thread->joined)) return false;
	#if __linux__ || __APPLE__
	return pthread_equal(pthread_self(), thread->handle) ? true : false;
	#elif _WIN32
	return GetCurrentThreadId() == GetThreadId(thread->handle);
	#endif
}

const void* getThreadNative(Thread thread)
{
	return &thread->handle;
}

static bool isMainThreadSet = false;

#if __linux__ || __APPLE__
static THREAD mainThread;
#elif _WIN32
static DWORD mainThread;
#endif

void setMainThread()
{
	if (isMainThreadSet) abort();
	#if __linux__ || __APPLE__
	mainThread = pthread_self();
	#elif _WIN32
	mainThread = GetCurrentThreadId();
	#endif
	isMainThreadSet = true;
}
bool isCurrentThreadMain()
{
	if (!isMainThreadSet) abort();
	#if __linux__ || __APPLE__
	return pthread_equal(mainThread, pthread_self()) ? true : false;
	#elif _WIN32
	return mainThread == GetCurrentThreadId();
	#endif
}
bool isThreadMain(Thread thread)
{
	assert(thread);
	if (!isMainThreadSet) abort();
	if (atomicLoad8(&thread->joined)) return false;
	#if __linux__ || __APPLE__
	return pthread_equal(mainThread, thread->handle) ? true : false;
	#elif _WIN32
	return mainThread == GetThreadId(thread->handle);
	#endif
}

// TODO: non unicode name support

bool getThreadName(char* name, size_t size)
{
	assert(name);
	assert(size > 0);

	#if __linux__ || __APPLE__
	if (pthread_getname_np(pthread_self(), name, size) != 0)
		return false;
	#elif _WIN32
	PWSTR wideName = NULL;
	if (FAILED(GetThreadDescription(GetCurrentThread(), &wideName)))
		return false;

	for (size_t i = 0; i < size; i++)
	{
		name[i] = (char)wideName[i];
		if (name[i] == '\0')
			break;
	}

	name[size - 1] = '\0';
	LocalFree(wideName);
	#endif

	return true;
}
bool setThreadName(const char* name)
{
	assert(name);
	assert(strlen(name) < 16);

	#if __linux__
	if (pthread_setname_np(pthread_self(), name) != 0)
		return false;
	#elif __APPLE__
	if (pthread_setname_np(name) != 0) abort();
	#elif _WIN32
	size_t nameLength = strlen(name);
	WCHAR* wideName = malloc((nameLength + 1) * sizeof(WCHAR));
	if (!wideName) abort();

	for (size_t i = 0; i < nameLength; i++)
		wideName[i] = (WCHAR)name[i];
	wideName[nameLength] = (WCHAR)'\0';

	HRESULT result = SetThreadDescription(GetCurrentThread(), wideName);
	free(wideName);

	if (FAILED(result))
		return false;
	#endif

	return true;
}

//**********************************************************************************************************************
void setThreadForegroundPriority()
{
	#if __linux__ || __APPLE__
	struct sched_param param; int policy;
	if (pthread_getschedparam(pthread_self(), &policy, &param) != 0) abort();
	if (param.sched_priority + 1 < sched_get_priority_max(policy))
		param.sched_priority++;
	if (pthread_setschedparam(pthread_self(), policy, &param) != 0) abort();
	#elif _WIN32
	if (!SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL)) abort();
	#endif
}
void setThreadBackgroundPriority()
{
	#if __linux__ || __APPLE__
	struct sched_param param; int policy;
	if (pthread_getschedparam(pthread_self(), &policy, &param) != 0) abort();
	if (param.sched_priority - 1 > sched_get_priority_min(policy))
		param.sched_priority--;
	if (pthread_setschedparam(pthread_self(), policy, &param) != 0) abort();
	#elif _WIN32
	if (!SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL)) abort();
	#endif
}
