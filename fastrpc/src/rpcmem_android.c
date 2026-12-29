/*
 * Copyright (c) 2019, The Linux Foundation. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 *    * Redistributions of source code must retain the above copyright
 *      notice, this list of conditions and the following disclaimer.
 *    * Redistributions in binary form must reproduce the above
 *      copyright notice, this list of conditions and the following
 *      disclaimer in the documentation and/or other materials provided
 *      with the distribution.
 *    * Neither the name of The Linux Foundation nor the names of its
 *      contributors may be used to endorse or promote products derived
 *      from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED "AS IS" AND ANY EXPRESS OR IMPLIED
 * WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR
 * BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE
 * OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN
 * IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "rpcmem.h"
#include "verify.h"
#include "fastrpc_internal.h"
#include "AEEQList.h"
#include "AEEstd.h"
#include "apps_std.h"

#include <stdlib.h>
#include <stdio.h>
#include <pthread.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <errno.h>
#include <linux/dma-heap.h>

#define PAGE_SIZE 4096
#define PAGE_MASK ~((uintptr_t)PAGE_SIZE - 1)

static QList rpclst;
static pthread_mutex_t rpcmt;
struct rpc_info
{
	QNode qn;
	void *buf;
	void *aligned_buf;
	int size;
	int fd;
};

extern int open_device_node(int domain);
static int rpcmem_open_dev()
{
	return open_device_node(3);
}

static int rpcmem_open_dma_heap()
{
	static int dma_heap_fd = -1;
	int fd;

	fd = __atomic_load_n(&dma_heap_fd, __ATOMIC_ACQUIRE);
	if (fd >= 0)
		return fd;

	fd = open("/dev/dma_heap/qcom,system", O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		fd = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		int expected = -1;
		if (!__atomic_compare_exchange_n(&dma_heap_fd, &expected, fd, 0,
						 __ATOMIC_RELEASE, __ATOMIC_ACQUIRE)) {
			close(fd);
			fd = expected;
		}
	}
	return fd;
}

void rpcmem_init()
{
	int fd;
	QList_Ctor(&rpclst);
	pthread_mutex_init(&rpcmt, 0);
}

void rpcmem_deinit()
{
	pthread_mutex_destroy(&rpcmt);
}

int rpcmem_to_fd_internal(void *po) {
	struct rpc_info *rinfo, *rfree = 0;
	QNode *pn, *pnn;

	pthread_mutex_lock(&rpcmt);
	QLIST_NEXTSAFE_FOR_ALL(&rpclst, pn, pnn)
	{
		rinfo = STD_RECOVER_REC(struct rpc_info, qn, pn);
		if (rinfo->aligned_buf == po)
		{
			rfree = rinfo;
			break;
		}
	}
	pthread_mutex_unlock(&rpcmt);

	if (rfree)
		return rfree->fd;

	return -1;
}

int rpcmem_to_fd(void *po) {
	return rpcmem_to_fd_internal(po);
}


void *rpcmem_alloc_internal(int heapid, uint32 flags, int size)
{
	struct rpc_info *rinfo = NULL;
	struct dma_heap_allocation_data heap_data;
	struct fastrpc_alloc_dma_buf buf;
	int alloc_fd = -1;
	int heap_fd;
	int nErr = 0;
	(void)heapid;
	(void)flags;

	VERIFY(size > 0);
	VERIFY(0 != (rinfo = calloc(1, sizeof(*rinfo))));

	heap_fd = rpcmem_open_dma_heap();
	if (heap_fd >= 0) {
		memset(&heap_data, 0, sizeof(heap_data));
		heap_data.len = ((size_t)size + PAGE_SIZE - 1) & ~(size_t)(PAGE_SIZE - 1);
		heap_data.fd = 0;
		heap_data.fd_flags = O_RDWR | O_CLOEXEC;
		heap_data.heap_flags = 0;
		if (ioctl(heap_fd, DMA_HEAP_IOCTL_ALLOC, &heap_data) == 0) {
			alloc_fd = (int)heap_data.fd;
		}
	}

	if (alloc_fd < 0) {
		int dev = rpcmem_open_dev();
		VERIFY(dev >= 0);
		buf.size = size + PAGE_SIZE;
		buf.fd = -1;
		buf.flags = 0;
		VERIFY((0 == ioctl(dev, FASTRPC_IOCTL_ALLOC_DMA_BUFF, (unsigned long)&buf)) || errno == ENOTTY);
		alloc_fd = buf.fd;
	}

	VERIFY(alloc_fd >= 0);
	rinfo->buf = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, alloc_fd, 0);
	VERIFY(rinfo->buf != MAP_FAILED && rinfo->buf != NULL);
	rinfo->fd = alloc_fd;
	rinfo->aligned_buf = rinfo->buf;
	rinfo->size = size;
	pthread_mutex_lock(&rpcmt);
	QList_AppendNode(&rpclst, &rinfo->qn);
	pthread_mutex_unlock(&rpcmt);

	return rinfo->aligned_buf;
bail:
	if (nErr)
	{
		if (alloc_fd >= 0)
		{
			close(alloc_fd);
		}
		if (rinfo)
		{
			free(rinfo);
		}
	}
	return 0;
}

void rpcmem_free_internal(void *po)
{
	struct rpc_info *rinfo, *rfree = 0;
	QNode *pn, *pnn;

	pthread_mutex_lock(&rpcmt);
	QLIST_NEXTSAFE_FOR_ALL(&rpclst, pn, pnn)
	{
		rinfo = STD_RECOVER_REC(struct rpc_info, qn, pn);
		if (rinfo->aligned_buf == po)
		{
			rfree = rinfo;
			QNode_Dequeue(&rinfo->qn);
			break;
		}
	}
	pthread_mutex_unlock(&rpcmt);
	if (rfree)
	{
		munmap(rfree->buf, rfree->size);
		if (rfree->fd >= 0)
			close(rfree->fd);
		free(rfree);
	}
}

void rpcmem_free(void* po) {
    rpcmem_free_internal(po);
}

void* rpcmem_alloc(int heapid, uint32 flags, int size) {
	return rpcmem_alloc_internal(heapid, flags, size);
}
