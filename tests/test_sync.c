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
#include "mpmt/thread.h"

#include <stdio.h>
#include <stdlib.h>

#define TEST_BUFFER_SIZE 100000

typedef struct LockingData
{
	size_t index;
	int buffer[TEST_BUFFER_SIZE * 2];
	Mutex mutex;
} LockingData;

static void onLockingTest(void* argument)
{
	LockingData* data = (LockingData*)argument;
	lockMutex(data->mutex);

	int value = 0;

	for (size_t i = 0; i < TEST_BUFFER_SIZE; i++)
	{
		data->buffer[data->index++] = value;
		value += 3;
	}

	unlockMutex(data->mutex);
}

inline static bool testLocking()
{
	LockingData* data = calloc(1, sizeof(LockingData));

	if (!data)
	{
		printf("testLocking: failed to allocate data.");
		return false;
	}

	Mutex mutex = createMutex();

	if (!mutex)
	{
		printf("testLocking: failed to create mutex.");
		free(data);
		return false;
	}

	data->mutex = mutex;

	Thread firstThread = createThread(onLockingTest, data);

	if (!firstThread)
	{
		printf("testLocking: failed to create first thread.");
		destroyMutex(mutex);
		free(data);
		return false;
	}

	Thread secondThread = createThread(onLockingTest, data);

	if (!secondThread)
	{
		printf("testLocking: failed to create second thread.");
		joinThread(secondThread);
		destroyThread(secondThread);
		destroyMutex(mutex);
		free(data);
		return false;
	}

	joinThread(secondThread);
	destroyThread(secondThread);
	joinThread(firstThread);
	destroyThread(firstThread);
	destroyMutex(mutex);

	for (size_t i = 0; i < 2; i++)
	{
		int value = 0;

		for (size_t j = 0; j < TEST_BUFFER_SIZE; j++)
		{
			if (data->buffer[j] != value)
			{
				printf("testLocking: incorrect buffer value. (index: %zu)", j);
				free(data);
				return false;
			}

			value += 3;
		}
	}

	free(data);
	return true;
}
inline static bool testTryLock()
{
	Mutex mutex = createMutex();

	if (!mutex)
	{
		printf("testTryLock: failed to create mutex.");
		return false;
	}

	bool result = tryLockMutex(mutex);

	if (!result)
	{
		printf("testTryLock: failed to try lock mutex.");
		destroyMutex(mutex);
		return false;
	}

	unlockMutex(mutex);
	destroyMutex(mutex);
	return true;
}

#define BARRIER_THREAD_COUNT 4
#define BARRIER_PHASE_COUNT 50
#define BARRIER_DROP_PHASES 10

typedef struct BarrierTestData
{
	Barrier barrier;
	Mutex mutex;
	size_t stages[BARRIER_THREAD_COUNT];
	size_t serialCounts[BARRIER_PHASE_COUNT];
	size_t phaseCount;
	bool failed;
} BarrierTestData;

typedef struct BarrierWorkerArg
{
	BarrierTestData* data;
	size_t threadIndex;
} BarrierWorkerArg;

static void runBarrierPhaseLoop(BarrierTestData* data, size_t idx,
	size_t firstParticipant, size_t stageOffset)
{
	for (size_t phase = 0; phase < data->phaseCount; phase++)
	{
		size_t expectedStage = phase + stageOffset;
		data->stages[idx] = expectedStage;

		if (waitBarrier(data->barrier))
		{
			lockMutex(data->mutex);
			data->serialCounts[phase]++;
			unlockMutex(data->mutex);
		}

		for (size_t i = firstParticipant; i < BARRIER_THREAD_COUNT; i++)
		{
			if (data->stages[i] != expectedStage)
			{
				lockMutex(data->mutex);
				data->failed = true;
				unlockMutex(data->mutex);
			}
		}

		waitBarrier(data->barrier);
	}
}

static void onBarrierPhasesTest(void* argument)
{
	BarrierWorkerArg* arg = (BarrierWorkerArg*)argument;
	runBarrierPhaseLoop(arg->data, arg->threadIndex, 0, 1);
}

static void onBarrierDropTest(void* argument)
{
	BarrierWorkerArg* arg = (BarrierWorkerArg*)argument;
	BarrierTestData* data = arg->data;
	size_t idx = arg->threadIndex;

	data->stages[idx] = 1;
	waitBarrier(data->barrier);

	if (idx == 0)
	{
		sleepThread(0.01);
		dropBarrier(data->barrier);
		return;
	}

	// Wait for thread 0 to drop while threads 1..N-1 are already waiting.
	waitBarrier(data->barrier);
	runBarrierPhaseLoop(data, idx, 1, 2);
}

inline static bool testBarrierSingle()
{
	destroyBarrier(NULL);

	Barrier barrier = createBarrier(1);
	if (!barrier)
	{
		printf("testBarrierSingle: failed to create barrier.\n");
		return false;
	}

	for (size_t i = 0; i < 5; i++)
	{
		if (!waitBarrier(barrier))
		{
			printf("testBarrierSingle: expected serial return for single-thread barrier.\n");
			destroyBarrier(barrier);
			return false;
		}
	}

	destroyBarrier(barrier);
	return true;
}

inline static bool runBarrierTest(const char* name, void (*worker)(void*), size_t phaseCount)
{
	BarrierTestData* data = calloc(1, sizeof(BarrierTestData));
	if (!data)
	{
		printf("%s: failed to allocate data.\n", name);
		return false;
	}
	data->phaseCount = phaseCount;

	data->barrier = createBarrier(BARRIER_THREAD_COUNT);
	if (!data->barrier)
	{
		printf("%s: failed to create barrier.\n", name);
		free(data);
		return false;
	}

	data->mutex = createMutex();
	if (!data->mutex)
	{
		printf("%s: failed to create mutex.\n", name);
		destroyBarrier(data->barrier);
		free(data);
		return false;
	}

	Thread threads[BARRIER_THREAD_COUNT];
	BarrierWorkerArg args[BARRIER_THREAD_COUNT];

	for (size_t i = 0; i < BARRIER_THREAD_COUNT; i++)
	{
		args[i].data = data;
		args[i].threadIndex = i;
		threads[i] = createThread(worker, &args[i]);
		if (!threads[i])
		{
			printf("%s: failed to create thread %zu.\n", name, i);
			for (size_t j = i; j < BARRIER_THREAD_COUNT; j++)
				dropBarrier(data->barrier);
			for (size_t j = 0; j < i; j++)
			{
				joinThread(threads[j]);
				destroyThread(threads[j]);
			}
			destroyMutex(data->mutex);
			destroyBarrier(data->barrier);
			free(data);
			return false;
		}
	}

	for (size_t i = 0; i < BARRIER_THREAD_COUNT; i++)
	{
		joinThread(threads[i]);
		destroyThread(threads[i]);
	}

	bool result = !data->failed;
	for (size_t phase = 0; phase < phaseCount; phase++)
	{
		if (data->serialCounts[phase] != 1)
		{
			printf("%s: expected 1 serial thread at phase %zu, got %zu.\n",
				name, phase, data->serialCounts[phase]);
			result = false;
			break;
		}
	}

	destroyMutex(data->mutex);
	destroyBarrier(data->barrier);
	free(data);
	return result;
}

inline static bool testBarrierPhases()
{
	return runBarrierTest("testBarrierPhases", onBarrierPhasesTest, BARRIER_PHASE_COUNT);
}

inline static bool testBarrierDrop()
{
	return runBarrierTest("testBarrierDrop", onBarrierDropTest, BARRIER_DROP_PHASES);
}

int main()
{
	bool result = testLocking();
	result &= testTryLock();
	result &= testBarrierSingle();
	result &= testBarrierPhases();
	result &= testBarrierDrop();
	return result ? EXIT_SUCCESS : EXIT_FAILURE;
}
