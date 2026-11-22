typedef unsigned int uint32_t;

enum LogLevel {
    LOG_DEBUG = 0,
    LOG_INFO,
    LOG_ERROR
};

struct Point {
    int x;
    int y;
};

typedef struct Node {
    uint32_t id;
    struct Point location;
    struct Node *next;
} Node;

Node *create_node(uint32_t id, int x, int y);
