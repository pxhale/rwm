#ifndef RWM_TREE_H
#define RWM_TREE_H

#include "helpers.h"

/* Binary layout tree node: internal nodes split space, leaves hold clients. */
typedef struct Tree Tree;
struct Tree {
	Tree *parent, *first, *second;
	void *client;
	Geometry geometry;
	int horizontal;
};

/* Spatial directions used for focus/move neighbor selection. */
enum Direction { LEFT, DOWN, UP, RIGHT };

/* Insert a client as a new leaf near a target leaf, creating a split branch. */
Tree *tree_insert(Tree **root, Tree *target, void *client, int horizontal);
/* Remove a leaf and collapse its parent branch to keep the tree binary. */
void tree_remove(Tree **root, Tree *leaf);
/* Recursively assign geometry to every node in the tree. */
void tree_arrange(Tree *root, Geometry area);
/* Find the nearest client leaf in a direction based on arranged geometry. */
Tree *tree_neighbor(Tree *root, const Tree *leaf, enum Direction direction);
/* Free the entire tree (used when tearing down workspaces). */
void tree_free(Tree *root);

#endif
