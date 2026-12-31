// SPDX-License-Identifier: BSD-2-Clause
// Private, bounded transfer between this test's decoder and renderer.
// Pass a send right, not a global IOSurface ID. The decoder retains the
// CVPixelBuffer until the renderer acknowledges command completion.
#pragma once
#include <mach/mach.h>
#include <spawn.h>
#include <sys/wait.h>
#include <IOSurface/IOSurface.h>

enum { TimeoutMS=12000, Slot=2 };
typedef struct {
    mach_msg_header_t header;
    mach_msg_body_t body;
    mach_msg_port_descriptor_t surface;
} Packet;

// Preserve unrelated registered ports. Use an empty slot only in this
// short-lived client and restore it immediately after spawning the child.
static int channel(pid_t *pid,char **args,mach_port_t *port) {
    mach_port_array_t ports=NULL;
    mach_msg_type_number_t n=0;
    if (mach_ports_lookup(mach_task_self(),&ports,&n)) return 1;
    int rc=1;
    if (n>Slot && pid && !ports[Slot]) {
        if (mach_port_allocate(mach_task_self(),MACH_PORT_RIGHT_RECEIVE,port) ||
            mach_port_insert_right(mach_task_self(),*port,*port,MACH_MSG_TYPE_MAKE_SEND)) goto done;
        ports[Slot]=*port;
        if (mach_ports_register(mach_task_self(),ports,n)) goto done;
        extern char **environ;
        rc=posix_spawn(pid,args[0],NULL,NULL,args,environ);
        ports[Slot]=MACH_PORT_NULL;
        if (mach_ports_register(mach_task_self(),ports,n)) rc=1;
        mach_port_deallocate(mach_task_self(),*port);
    } else if (n>Slot && !pid && MACH_PORT_VALID(ports[Slot])) {
        *port=ports[Slot];
        ports[Slot]=MACH_PORT_NULL;
        rc=mach_ports_register(mach_task_self(),ports,n);
    }
done:
    for (unsigned i=0;i<n;++i)
        if (MACH_PORT_VALID(ports[i])) mach_port_deallocate(mach_task_self(),ports[i]);
    vm_deallocate(mach_task_self(),(vm_address_t)ports,n*sizeof(*ports));
    return rc;
}

static int sendFrame(mach_port_t port,IOSurfaceRef surface,unsigned idx) {
    mach_port_t ack=MACH_PORT_NULL;
    if (!surface || mach_port_allocate(mach_task_self(),MACH_PORT_RIGHT_RECEIVE,&ack)) return 1;
    Packet packet={};
    packet.header.msgh_bits=MACH_MSGH_BITS_COMPLEX | MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND,MACH_MSG_TYPE_MAKE_SEND_ONCE);
    packet.header.msgh_remote_port=port;
    packet.header.msgh_local_port=ack;
    packet.header.msgh_id=(mach_msg_id_t)idx+1;
    packet.body.msgh_descriptor_count=1;
    packet.surface.name=IOSurfaceCreateMachPort(surface);
    packet.surface.disposition=MACH_MSG_TYPE_COPY_SEND;
    packet.surface.type=MACH_MSG_PORT_DESCRIPTOR;
    int rc=1;
    if (MACH_PORT_VALID(packet.surface.name)) {
        rc=mach_msg(&packet.header,MACH_SEND_MSG|MACH_SEND_TIMEOUT,sizeof packet,0,MACH_PORT_NULL,TimeoutMS,MACH_PORT_NULL);
        mach_port_deallocate(mach_task_self(),packet.surface.name);
    }
    if (!rc) {
        struct { mach_msg_header_t header; mach_msg_trailer_t trailer; } reply={};
        rc=mach_msg(&reply.header,MACH_RCV_MSG|MACH_RCV_TIMEOUT,0,sizeof reply,ack,TimeoutMS,MACH_PORT_NULL);
        if (!rc && reply.header.msgh_id!=(mach_msg_id_t)idx+1) rc=1;
    }
    mach_port_mod_refs(mach_task_self(),ack,MACH_PORT_RIGHT_RECEIVE,-1);
    return rc;
}

static IOSurfaceRef receiveFrame(mach_port_t port,unsigned idx,mach_port_t *ack) {
    struct { Packet p; mach_msg_trailer_t trailer; } msg={};
    mach_msg_header_t *head=&msg.p.header;
    if (mach_msg(head,MACH_RCV_MSG|MACH_RCV_TIMEOUT,0,sizeof msg,port,TimeoutMS,MACH_PORT_NULL)) return NULL;
    if (!(head->msgh_bits&MACH_MSGH_BITS_COMPLEX) || head->msgh_size!=sizeof(Packet) ||
        head->msgh_id!=(mach_msg_id_t)idx+1 || !MACH_PORT_VALID(head->msgh_remote_port) ||
        msg.p.body.msgh_descriptor_count!=1 || msg.p.surface.type!=MACH_MSG_PORT_DESCRIPTOR) {
        mach_msg_destroy(head);
        return NULL;
    }
    IOSurfaceRef s=IOSurfaceLookupFromMachPort(msg.p.surface.name);
    *ack=head->msgh_remote_port;
    head->msgh_remote_port=MACH_PORT_NULL;
    mach_msg_destroy(head);
    return s;
}

static int replyFrame(mach_port_t ack,unsigned idx,BOOL ok) {
    mach_msg_header_t h={};
    h.msgh_bits=MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE,0);
    h.msgh_remote_port=ack;
    h.msgh_id=ok ? (mach_msg_id_t)idx+1 : -1;
    return mach_msg(&h,MACH_SEND_MSG|MACH_SEND_TIMEOUT,sizeof h,0,MACH_PORT_NULL,TimeoutMS,MACH_PORT_NULL);
}
