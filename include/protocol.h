#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stddef.h>
#include <sys/types.h>
#include <zmq.h>

enum
{
    PATH_SIZE = 64,
    MAX_TEXT_SIZE = 100000000
};

typedef enum MessageType
{
    PING,
    PONG,
    SEARCH,
    RESULT,
    SEARCH_ERROR
} MessageType;

typedef struct Message
{
    MessageType type;
    unsigned long request_id;
    int node_id;
    pid_t path[PATH_SIZE];
    int path_size;
    int step;
    size_t text_size;
} Message;

void *open_inbox(void *context, pid_t controller_pid, pid_t pid);
int send_message(void *context, pid_t controller_pid, const Message *message, const char *first, size_t first_size, const char *second, size_t second_size);
int read_message(zmq_msg_t *frame, Message *message);

#endif
