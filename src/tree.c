#include <limits.h>
#include <stdlib.h>

#include "tree.h"

/* Insert a client leaf beside target; first insertion creates the root leaf. */
Tree *
tree_insert(Tree **root, Tree *target, void *client, int horizontal)
{
	Tree *leaf = calloc(1, sizeof(*leaf));
	Tree *branch;
	/* Allocation failure is reported to the caller so it can fall back safely. */
	if (!leaf)
		return NULL;
	leaf->client = client;
	/* The first managed client becomes the sole root node. */
	if (!*root) {
		*root = leaf;
		return leaf;
	}
	/* A target is required once the tree has content; reject invalid inserts. */
	if (!target || !target->client) {
		free(leaf);
		return NULL;
	}
	/* Split the target leaf by replacing it with a branch containing both leaves. */
	branch = calloc(1, sizeof(*branch));
	if (!branch) {
		free(leaf);
		return NULL;
	}
	branch->parent = target->parent;
	branch->first = target;
	branch->second = leaf;
	branch->horizontal = horizontal;
	/* Rewire the parent (or root) to point at the new branch. */
	if (!target->parent)
		*root = branch;
	else if (target->parent->first == target)
		target->parent->first = branch;
	else
		target->parent->second = branch;
	target->parent = branch;
	leaf->parent = branch;
	return leaf;
}

/* Remove a leaf and splice its sibling up to preserve a compact binary tree. */
void
tree_remove(Tree **root, Tree *leaf)
{
	Tree *parent, *sibling;
	if (!leaf)
		return;
	parent = leaf->parent;
	/* Removing the last node empties the tree. */
	if (!parent) {
		*root = NULL;
		free(leaf);
		return;
	}
	/* Promote the surviving sibling into the removed branch's position. */
	sibling = parent->first == leaf ? parent->second : parent->first;
	sibling->parent = parent->parent;
	if (!parent->parent)
		*root = sibling;
	else if (parent->parent->first == parent)
		parent->parent->first = sibling;
	else
		parent->parent->second = sibling;
	free(leaf);
	free(parent);
}

/* Compute layout rectangles: leaves take the area, branches split it in half. */
void
tree_arrange(Tree *root, Geometry area)
{
	Geometry first, second;
	if (!root)
		return;
	root->geometry = area;
	/* Leaf nodes own their area directly; internal nodes distribute to children. */
	if (root->client)
		return;
	first = second = area;
	/* Horizontal splits divide width; vertical splits divide height. */
	if (root->horizontal) {
		first.width = area.width / 2;
		second.x += first.width;
		second.width -= first.width;
	} else {
		first.height = area.height / 2;
		second.y += first.height;
		second.height -= first.height;
	}
	tree_arrange(root->first, first);
	tree_arrange(root->second, second);
}

/* Evaluate one leaf candidate and keep it if it is the closest in the direction. */
static void
consider(Tree *node, const Tree *leaf, enum Direction direction,
	Tree **best, long long *best_gap, long long *best_distance, long long *best_offset)
{
	long long dx, dy, distance, offset, gap, a_start, a_end, b_start, b_end;
	Geometry a, b;
	if (!node)
		return;
	/* Walk internal nodes depth-first to inspect all leaf clients. */
	if (!node->client) {
		consider(node->first, leaf, direction, best, best_gap, best_distance, best_offset);
		consider(node->second, leaf, direction, best, best_gap, best_distance, best_offset);
		return;
	}
	/* A window is not its own neighbor. */
	if (node == leaf)
		return;
	a = leaf->geometry;
	b = node->geometry;
	/* Compare center points to determine whether candidate lies in the direction. */
	dx = (long long)b.x * 2 + b.width - ((long long)a.x * 2 + a.width);
	dy = (long long)b.y * 2 + b.height - ((long long)a.y * 2 + a.height);
	if ((direction == LEFT && dx >= 0) || (direction == RIGHT && dx <= 0) ||
	    (direction == UP && dy >= 0) || (direction == DOWN && dy <= 0))
		return;
	/* Prefer smaller axis distance, then overlap/gap, then perpendicular offset. */
	distance = direction == LEFT || direction == RIGHT ? llabs(dx) : llabs(dy);
	offset = direction == LEFT || direction == RIGHT ? llabs(dy) : llabs(dx);
	a_start = direction == LEFT || direction == RIGHT ? a.y : a.x;
	a_end = a_start + (direction == LEFT || direction == RIGHT ? a.height : a.width);
	b_start = direction == LEFT || direction == RIGHT ? b.y : b.x;
	b_end = b_start + (direction == LEFT || direction == RIGHT ? b.height : b.width);
	/* Zero gap means projected overlap; positive gap penalizes separated candidates. */
	gap = a_end <= b_start ? b_start - a_end + 1 :
		b_end <= a_start ? a_start - b_end + 1 : 0;
	if (gap < *best_gap || (gap == *best_gap && (distance < *best_distance ||
	    (distance == *best_distance && offset < *best_offset)))) {
		*best = node;
		*best_gap = gap;
		*best_distance = distance;
		*best_offset = offset;
	}
}

/* Pick the nearest leaf client in a direction, or NULL when none exists. */
Tree *
tree_neighbor(Tree *root, const Tree *leaf, enum Direction direction)
{
	Tree *best = NULL;
	long long gap = LLONG_MAX, distance = LLONG_MAX, offset = LLONG_MAX;
	if (leaf)
		consider(root, leaf, direction, &best, &gap, &distance, &offset);
	return best;
}

/* Recursively free all nodes in a layout tree. */
void
tree_free(Tree *root)
{
	if (root) {
		tree_free(root->first);
		tree_free(root->second);
		free(root);
	}
}
