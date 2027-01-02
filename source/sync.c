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

#include "mpmt/sync.h"
#include "mpmt/atomic.h"

#include <assert.h>
#include <stdlib.h>

#if __linux__ || __APPLE__
#include <pthread.h>
#define MUTEX pthread_mutex_t
#define COND pthread_cond_t
#elif _WIN32
#include <windows.h>
#define MUTEX CRITICAL_SECTION
#define COND CONDITION_VARIABLE
#else
#error Unknown operating system
#endif

struct Mutex_T
{
	MUTEX handle;
};

struct Cond_T
{
	COND handle;
};

struct Barrier_T
{
	MUTEX mutex;
	COND cond;
	size_t expected;
	size_t waiting;
	size_t phase;
};

Mutex createMutex()
{
	Mutex mutex = malloc(sizeof(Mutex_T));
	if (!mutex)
		return NULL;

	#if __linux__ || __APPLE__
	if (pthread_mutex_init(&mutex->handle, NULL) != 0)
	{
		free(mutex);
		return NULL;
	}
	#elif _WIN32
	InitializeCriticalSection(&mutex->handle);
	#endif

	return mutex;
}
void destroyMutex(Mutex mutex)
{
	if (!mutex)
		return;

	#if __linux__ || __APPLE__
	if (pthread_mutex_destroy(&mutex->handle) != 0) abort();
	#elif _WIN32
	DeleteCriticalSection(&mutex->handle);
	#endif
	free(mutex);
}

//**********************************************************************************************************************
void lockMutex(Mutex mutex)
{
	assert(mutex);

	#if __linux__ || __APPLE__
	if (pthread_mutex_lock(&mutex->handle) != 0) abort();
	#elif _WIN32
	EnterCriticalSection(&mutex->handle);
	#endif
}
void unlockMutex(Mutex mutex)
{
	assert(mutex);

	#if __linux__ || __APPLE__
	if (pthread_mutex_unlock(&mutex->handle) != 0) abort();
	#elif _WIN32
	LeaveCriticalSection(&mutex->handle);
	#endif
}
bool tryLockMutex(Mutex mutex)
{
	assert(mutex);

	#if __linux__ || __APPLE__
	bool result = pthread_mutex_trylock(&mutex->handle) == 0;
	#elif _WIN32
	bool result = TryEnterCriticalSection(&mutex->handle) == TRUE;
	#endif
	return result;
}

const void* getMutexNative(Mutex mutex)
{
	return &mutex->handle;
}

//**********************************************************************************************************************
Cond createCond()
{
	Cond cond = malloc(sizeof(Cond_T));
	if (!cond)
		return NULL;

	#if __linux__ || __APPLE__
	if (pthread_cond_init(&cond->handle, NULL) != 0)
	{
		free(cond);
		return NULL;
	}
	#elif _WIN32
	InitializeConditionVariable(&cond->handle);
	#endif
	return cond;
}
void destroyCond(Cond cond)
{
	if (!cond)
		return;

	#if __linux__ || __APPLE__
	if (pthread_cond_destroy(&cond->handle) != 0) abort();
	#endif
	free(cond);
}

void signalCond(Cond cond)
{
	assert(cond);
	#if __linux__ || __APPLE__
	if (pthread_cond_signal(&cond->handle) != 0) abort();
	#elif _WIN32
	WakeConditionVariable(&cond->handle);
	#endif
}
void broadcastCond(Cond cond)
{
	assert(cond);
	#if __linux__ || __APPLE__
	if (pthread_cond_broadcast(&cond->handle) != 0) abort();
	#elif _WIN32
	WakeAllConditionVariable(&cond->handle);
	#endif
}

void waitCond(Cond cond, Mutex mutex)
{
	assert(cond);
	assert(mutex);

	#if __linux__ || __APPLE__
	if (pthread_cond_wait(&cond->handle, &mutex->handle) != 0) abort();
	#elif _WIN32
	if (SleepConditionVariableCS(&cond->handle,
		&mutex->handle, INFINITE) != TRUE) abort();
	#endif
}

const void* getCondNative(Cond cond)
{
	return &cond->handle;
}

//**********************************************************************************************************************
static inline void lockBarrierMutex(MUTEX* mutex)
{
	#if __linux__ || __APPLE__
	if (pthread_mutex_lock(mutex) != 0) abort();
	#elif _WIN32
	EnterCriticalSection(mutex);
	#endif
}
static inline void unlockBarrierMutex(MUTEX* mutex)
{
	#if __linux__ || __APPLE__
	if (pthread_mutex_unlock(mutex) != 0) abort();
	#elif _WIN32
	LeaveCriticalSection(mutex);
	#endif
}
static inline void broadcastBarrierCond(COND* cond)
{
	#if __linux__ || __APPLE__
	if (pthread_cond_broadcast(cond) != 0) abort();
	#elif _WIN32
	WakeAllConditionVariable(cond);
	#endif
}
static inline void waitBarrierCond(COND* cond, MUTEX* mutex)
{
	#if __linux__ || __APPLE__
	if (pthread_cond_wait(cond, mutex) != 0) abort();
	#elif _WIN32
	if (SleepConditionVariableCS(cond, mutex, INFINITE) != TRUE) abort();
	#endif
}

Barrier createBarrier(size_t count)
{
	assert(count > 0);
	if (count == 0)
		return NULL;

	Barrier barrier = malloc(sizeof(Barrier_T));
	if (!barrier)
		return NULL;

	#if __linux__ || __APPLE__
	if (pthread_mutex_init(&barrier->mutex, NULL) != 0)
	{
		free(barrier);
		return NULL;
	}
	if (pthread_cond_init(&barrier->cond, NULL) != 0)
	{
		pthread_mutex_destroy(&barrier->mutex);
		free(barrier);
		return NULL;
	}
	#elif _WIN32
	InitializeCriticalSection(&barrier->mutex);
	InitializeConditionVariable(&barrier->cond);
	#endif

	barrier->expected = count;
	barrier->waiting = 0;
	barrier->phase = 0;
	return barrier;
}
void destroyBarrier(Barrier barrier)
{
	if (!barrier)
		return;

	#if __linux__ || __APPLE__
	if (pthread_cond_destroy(&barrier->cond) != 0) abort();
	if (pthread_mutex_destroy(&barrier->mutex) != 0) abort();
	#elif _WIN32
	DeleteCriticalSection(&barrier->mutex);
	#endif
	free(barrier);
}

bool waitBarrier(Barrier barrier)
{
	assert(barrier);
	lockBarrierMutex(&barrier->mutex);

	assert(barrier->expected > 0);
	size_t phase = barrier->phase;
	barrier->waiting++;

	if (barrier->waiting >= barrier->expected)
	{
		barrier->waiting = 0;
		barrier->phase++;
		broadcastBarrierCond(&barrier->cond);
		unlockBarrierMutex(&barrier->mutex);
		return true;
	}

	while (barrier->phase == phase)
		waitBarrierCond(&barrier->cond, &barrier->mutex);

	unlockBarrierMutex(&barrier->mutex);
	return false;
}
void dropBarrier(Barrier barrier)
{
	assert(barrier);
	lockBarrierMutex(&barrier->mutex);

	assert(barrier->expected > 0);
	barrier->expected--;

	if (barrier->waiting > 0 && barrier->waiting >= barrier->expected)
	{
		barrier->waiting = 0;
		barrier->phase++;
		broadcastBarrierCond(&barrier->cond);
	}

	unlockBarrierMutex(&barrier->mutex);
}