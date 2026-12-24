#include "protocol.h"

#include <stdio.h>
#include <string.h>

static void make_address(char address[80], pid_t controller_pid, pid_t pid)
{
    snprintf(address, 80, "ipc://@lab46-%ld-%ld", (long)controller_pid, (long)pid);
}

void *open_inbox(void *context, pid_t controller_pid, pid_t pid)
{
    char address[80];
    make_address(address, controller_pid, pid);

    void *socket = zmq_socket(context, ZMQ_PULL);
    if (socket != NULL && zmq_bind(socket, address) == -1)
    {
        zmq_close(socket);
        return NULL;
    }

    return socket;
}

int send_message(void *context, pid_t controller_pid, const Message *message, const char *first, size_t first_size, const char *second, size_t second_size)
{
    void *socket = zmq_socket(context, ZMQ_PUSH);
    if (socket == NULL)
    {
        return 0;
    }

    int linger = 1000;
    int timeout = 250;
    int immediate = 1;
    char address[80];
    make_address(address, controller_pid, message->path[message->step]);

    if (zmq_setsockopt(socket, ZMQ_LINGER, &linger, sizeof(linger)) == -1 || zmq_setsockopt(socket, ZMQ_SNDTIMEO, &timeout, sizeof(timeout)) == -1 || zmq_setsockopt(socket, ZMQ_IMMEDIATE, &immediate, sizeof(immediate)) == -1 || zmq_connect(socket, address) == -1)
    {
        zmq_close(socket);
        return 0;
    }

    zmq_msg_t frame;
    if (zmq_msg_init_size(&frame, sizeof(*message) + first_size + second_size) == -1)
    {
        zmq_close(socket);
        return 0;
    }

    char *data = zmq_msg_data(&frame);
    memcpy(data, message, sizeof(*message));
    if (first_size > 0)
    {
        memcpy(data + sizeof(*message), first, first_size);
    }
    if (second_size > 0)
    {
        memcpy(data + sizeof(*message) + first_size, second, second_size);
    }

    int sent = zmq_msg_send(&frame, socket, 0);
    zmq_msg_close(&frame);
    zmq_close(socket);
    return sent != -1;
}

int read_message(zmq_msg_t *frame, Message *message)
{
    if (zmq_msg_size(frame) < sizeof(*message))
    {
        return 0;
    }
    memcpy(message, zmq_msg_data(frame), sizeof(*message));
    return message->path_size >= 2 && message->path_size <= PATH_SIZE && message->step >= 0 && message->step < message->path_size;
}
