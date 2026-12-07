#ifndef RWM_TREE_H
#define RWM_TREE_H

#include "helpers.h"

typedef struct Tree Tree;
struct Tree {
	Tree *parent, *first, *second;
	void *client;
	Geometry geometry;
	int horizontal;
};

enum Direction { LEFT, DOWN, UP, RIGHT };

Tree *tree_insert(Tree **root, Tree *target, void *client, int horizontal);
void tree_remove(Tree **root, Tree *leaf);
void tree_arrange(Tree *root, Geometry area);
Tree *tree_neighbor(Tree *root, const Tree *leaf, enum Direction direction);
void tree_free(Tree *root);

#endif
