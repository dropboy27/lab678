#include "protocol.h"

#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct Node
{
    int id;
    pid_t pid;
    int alive;
    int available;
    struct Node *parent;
    struct Node *left;
    struct Node *right;
} Node;

typedef struct Pending
{
    Message message;
    struct Pending *next;
} Pending;

typedef struct Controller
{
    void *context;
    void *inbox;
    Node *root;
    Pending *pending;
    unsigned long next_request;
} Controller;

static Node *find_node(Node *node, int id)
{
    if (node == NULL || node->id == id)
    {
        return node;
    }
    Node *found = find_node(node->left, id);
    if (found != NULL)
    {
        return found;
    }
    return find_node(node->right, id);
}

static const Node *find_process(const Node *node, pid_t pid)
{
    if (node == NULL || (node->alive && node->pid == pid))
    {
        return node;
    }
    const Node *found = find_process(node->left, pid);
    if (found != NULL)
    {
        return found;
    }
    return find_process(node->right, pid);
}

static int subtree_size(const Node *node)
{
    if (node == NULL)
    {
        return 0;
    }
    return 1 + subtree_size(node->left) + subtree_size(node->right);
}

static Node *choose_parent(Node *node)
{
    while (node != NULL && node->left != NULL && node->right != NULL)
    {
        if (subtree_size(node->left) <= subtree_size(node->right))
        {
            node = node->left;
        }
        else
        {
            node = node->right;
        }
    }
    return node;
}

static void insert_node(Node **root, Node *node, Node *parent)
{
    node->parent = parent;
    if (parent == NULL)
    {
        *root = node;
    }
    else if (parent->left == NULL)
    {
        parent->left = node;
    }
    else
    {
        parent->right = node;
    }
}

static void make_path(Message *message, const Node *node)
{
    if (node->parent != NULL)
    {
        make_path(message, node->parent);
    }
    message->path[message->path_size] = node->pid;
    message->path_size++;
}

static Message make_request(Controller *controller, const Node *node, MessageType type)
{
    Message message = {0};
    message.type = type;
    message.node_id = node->id;
    message.request_id = controller->next_request++;
    message.path[0] = getpid();
    message.path_size = 1;
    message.step = 1;
    make_path(&message, node);
    return message;
}

static int available(const Node *node)
{
    while (node != NULL)
    {
        if (!node->alive)
        {
            return 0;
        }
        node = node->parent;
    }
    return 1;
}

static void check_workers(Node *node)
{
    if (node == NULL)
    {
        return;
    }
    if (node->alive && waitpid(node->pid, NULL, WNOHANG) == node->pid)
    {
        node->alive = 0;
    }
    check_workers(node->left);
    check_workers(node->right);
}

static void stop_worker(Node *node)
{
    if (node->alive)
    {
        kill(node->pid, SIGKILL);
        waitpid(node->pid, NULL, 0);
        node->alive = 0;
    }
}

static void delete_tree(Node *node)
{
    if (node == NULL)
    {
        return;
    }
    delete_tree(node->left);
    delete_tree(node->right);
    stop_worker(node);
    free(node);
}

static unsigned long receive_reply(Controller *controller)
{
    zmq_msg_t frame;
    zmq_msg_init(&frame);
    Message reply;
    unsigned long pong = 0;

    if (zmq_msg_recv(&frame, controller->inbox, ZMQ_DONTWAIT) != -1 && read_message(&frame, &reply) && reply.step == 0)
    {
        if (reply.type == PONG)
        {
            pong = reply.request_id;
        }
        else if (reply.type == RESULT || reply.type == SEARCH_ERROR)
        {
            Pending **entry = &controller->pending;
            while (*entry != NULL && (*entry)->message.request_id != reply.request_id)
            {
                entry = &(*entry)->next;
            }
            if (*entry != NULL)
            {
                Pending *search = *entry;
                if (reply.type == RESULT)
                {
                    printf("Ok:%d:", search->message.node_id);
                }
                else
                {
                    printf("Error:%d: ", search->message.node_id);
                }

                const char *data = zmq_msg_data(&frame);
                fwrite(data + sizeof(reply), 1, zmq_msg_size(&frame) - sizeof(reply), stdout);
                putchar('\n');
                *entry = search->next;
                free(search);
            }
        }
    }

    zmq_msg_close(&frame);
    return pong;
}

static void check_searches(Controller *controller)
{
    Pending **entry = &controller->pending;
    while (*entry != NULL)
    {
        Pending *search = *entry;
        int i = 1;
        while (i < search->message.path_size && find_process(controller->root, search->message.path[i]) != NULL)
        {
            i++;
        }

        if (i == search->message.path_size)
        {
            entry = &search->next;
        }
        else
        {
            printf("Error:%d: Node is unavailable\n", search->message.node_id);
            *entry = search->next;
            free(search);
        }
    }
}

static int ping_node(Controller *controller, const Node *node)
{
    if (!available(node))
    {
        return 0;
    }

    Message ping = make_request(controller, node, PING);
    if (!send_message(controller->context, getpid(), &ping, NULL, 0, NULL, 0))
    {
        return 0;
    }

    zmq_pollitem_t item = {controller->inbox, 0, ZMQ_POLLIN, 0};
    while (zmq_poll(&item, 1, 1500) > 0)
    {
        if (receive_reply(controller) == ping.request_id)
        {
            return 1;
        }
    }
    return 0;
}

static void create_node(Controller *controller, int id)
{
    if (find_node(controller->root, id) != NULL)
    {
        puts("Error: Already exists");
        return;
    }

    Node *parent = choose_parent(controller->root);
    if (parent != NULL && !ping_node(controller, parent))
    {
        puts("Error: Parent is unavailable");
        return;
    }

    Node *node = calloc(1, sizeof(*node));
    if (node == NULL)
    {
        puts("Error: Out of memory");
        return;
    }

    char controller_pid[32];
    snprintf(controller_pid, sizeof(controller_pid), "%ld", (long)getpid());
    pid_t pid = fork();
    if (pid == 0)
    {
        execl("./worker", "worker", controller_pid, (char *)NULL);
        _exit(1);
    }
    if (pid == -1)
    {
        free(node);
        puts("Error: Could not start worker");
        return;
    }

    node->id = id;
    node->pid = pid;
    node->alive = 1;
    node->parent = parent;

    if (!ping_node(controller, node))
    {
        stop_worker(node);
        free(node);
        puts("Error: Could not start worker");
        return;
    }

    insert_node(&controller->root, node, parent);
    printf("Ok: %ld\n", (long)pid);
}

static void rebuild(Node *node, Node *removed, Node **root, Node **dead)
{
    if (node == NULL)
    {
        return;
    }

    Node *left = node->left;
    Node *right = node->right;
    if (node != removed)
    {
        node->left = NULL;
        node->right = NULL;
        if (node->alive)
        {
            insert_node(root, node, choose_parent(*root));
        }
        else
        {
            node->right = *dead;
            *dead = node;
        }
    }

    rebuild(left, removed, root, dead);
    rebuild(right, removed, root, dead);
}

static void remove_node(Controller *controller, int id)
{
    Node *node = find_node(controller->root, id);
    if (node == NULL)
    {
        puts("Error: Not found");
        return;
    }
    if (!ping_node(controller, node))
    {
        puts("Error: Node is unavailable");
        return;
    }

    stop_worker(node);
    Node *old_root = controller->root;
    Node *dead = NULL;
    controller->root = NULL;
    rebuild(old_root, node, &controller->root, &dead);
    free(node);

    while (dead != NULL)
    {
        Node *next = dead->right;
        dead->right = NULL;
        insert_node(&controller->root, dead, choose_parent(controller->root));
        dead = next;
    }

    puts("Ok");
}

static void check_branch(Controller *controller, Node *node, int parent_available)
{
    if (node == NULL)
    {
        return;
    }

    node->available = parent_available && ping_node(controller, node);
    check_branch(controller, node->left, node->available);
    check_branch(controller, node->right, node->available);
}

static void print_unavailable(const Node *node, int *printed)
{
    if (node == NULL)
    {
        return;
    }

    if (!node->available)
    {
        if (*printed)
        {
            putchar(';');
        }
        printf("%d", node->id);
        *printed = 1;
    }
    print_unavailable(node->left, printed);
    print_unavailable(node->right, printed);
}

static void ping_all(Controller *controller)
{
    check_branch(controller, controller->root, 1);
    printf("Ok: ");
    int printed = 0;
    print_unavailable(controller->root, &printed);
    if (!printed)
    {
        printf("-1");
    }
    putchar('\n');
}

static void send_search(Controller *controller, int id, const char *text, const char *pattern)
{
    Node *node = find_node(controller->root, id);
    if (node == NULL)
    {
        printf("Error:%d: Not found\n", id);
        return;
    }
    if (!available(node))
    {
        printf("Error:%d: Node is unavailable\n", id);
        return;
    }

    size_t text_size = strcspn(text, "\r\n");
    size_t pattern_size = strcspn(pattern, "\r\n");
    if (text_size > MAX_TEXT_SIZE)
    {
        printf("Error:%d: Text is too long\n", id);
        return;
    }

    Pending *search = malloc(sizeof(*search));
    if (search == NULL)
    {
        printf("Error:%d: Out of memory\n", id);
        return;
    }

    search->message = make_request(controller, node, SEARCH);
    search->message.text_size = text_size;
    if (!send_message(controller->context, getpid(), &search->message, text, text_size, pattern, pattern_size))
    {
        printf("Error:%d: Node is unavailable\n", id);
        free(search);
        return;
    }

    search->next = controller->pending;
    controller->pending = search;
}

static void read_search(Controller *controller, int id)
{
    char *text = NULL;
    char *pattern = NULL;
    size_t text_capacity = 0;
    size_t pattern_capacity = 0;

    if (getline(&text, &text_capacity, stdin) != -1 && getline(&pattern, &pattern_capacity, stdin) != -1)
    {
        send_search(controller, id, text, pattern);
    }

    free(text);
    free(pattern);
}

static void command(Controller *controller, const char *line)
{
    char name[32];
    long id;
    int fields = sscanf(line, "%31s %ld", name, &id);
    if (fields < 1)
    {
        return;
    }

    if (strcmp(name, "pingall") == 0)
    {
        ping_all(controller);
    }
    else if (fields == 2 && id >= INT_MIN && id <= INT_MAX)
    {
        if (strcmp(name, "create") == 0)
        {
            create_node(controller, (int)id);
        }
        else if (strcmp(name, "remove") == 0)
        {
            remove_node(controller, (int)id);
        }
        else if (strcmp(name, "exec") == 0)
        {
            read_search(controller, (int)id);
        }
    }
}

static void run(Controller *controller)
{
    char *line = NULL;
    size_t capacity = 0;
    int input_open = 1;

    while (input_open || controller->pending != NULL)
    {
        zmq_pollitem_t items[2] =
        {
            {controller->inbox, 0, ZMQ_POLLIN, 0},
            {NULL, STDIN_FILENO, ZMQ_POLLIN, 0}
        };
        if (zmq_poll(items, 1 + input_open, 100) == -1)
        {
            break;
        }

        if (items[0].revents & ZMQ_POLLIN)
        {
            receive_reply(controller);
        }
        check_workers(controller->root);
        check_searches(controller);

        if (input_open && (items[1].revents & (ZMQ_POLLIN | ZMQ_POLLERR)))
        {
            if (getline(&line, &capacity, stdin) == -1)
            {
                input_open = 0;
            }
            else
            {
                command(controller, line);
            }
        }
    }
    free(line);
}

int main(void)
{
    Controller controller = {0};
    controller.next_request = 1;
    controller.context = zmq_ctx_new();
    if (controller.context == NULL)
    {
        return 1;
    }

    controller.inbox = open_inbox(controller.context, getpid(), getpid());
    if (controller.inbox == NULL)
    {
        perror("open_inbox");
        zmq_ctx_term(controller.context);
        return 1;
    }

    setbuf(stdin, NULL);
    setbuf(stdout, NULL);
    run(&controller);

    while (controller.pending != NULL)
    {
        Pending *search = controller.pending;
        controller.pending = search->next;
        free(search);
    }

    delete_tree(controller.root);
    zmq_close(controller.inbox);
    zmq_ctx_term(controller.context);
    return 0;
}
