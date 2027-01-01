// A self-referential member (pointee == container) would be an
// infinite-size Option field; it stays on the member wall.
#include <stdlib.h>
struct node { unsigned short n; struct node *next; unsigned char tail[]; };

void link_node(struct node *a) {
  a->next = malloc(sizeof(struct node) + 4);
}
