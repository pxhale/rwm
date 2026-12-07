#include <assert.h>
#include <stdio.h>

#include "../src/helpers.h"
#include "../src/tree.h"

int
main(void)
{
	XConfigureRequestEvent request = { 0 };
	XWindowChanges changes;
	Geometry geometry;
	Tree *root = NULL, *one, *two, *three;
	int clients[] = { 1, 2, 3 };

	assert(clean_modifiers(Mod4Mask | ShiftMask | LockMask | Mod2Mask |
		Button1Mask, Mod2Mask) == (Mod4Mask | ShiftMask));
	assert(clean_modifiers(Mod4Mask | Mod2Mask, Mod3Mask) ==
		(Mod4Mask | Mod2Mask));
	assert(clean_modifiers(LockMask | Mod3Mask, Mod3Mask) == 0);
	assert(clean_modifiers(Mod4Mask | Mod2Mask, 0) == (Mod4Mask | Mod2Mask));

	request.x = -20;
	request.y = 42;
	request.width = 640;
	request.height = 480;
	request.border_width = 3;
	request.above = 123;
	request.detail = Below;
	changes = configure_changes(&request);
	assert(changes.x == -20 && changes.y == 42);
	assert(changes.width == 640 && changes.height == 480);
	assert(changes.border_width == 3 && changes.sibling == 123);
	assert(changes.stack_mode == Below);

	geometry = tile_geometry(0, 1, 0, 20, 1000, 600, 2, 60);
	assert(geometry.x == 0 && geometry.y == 20);
	assert(geometry.width == 996 && geometry.height == 596);
	geometry = tile_geometry(0, 3, 0, 20, 1000, 600, 2, 60);
	assert(geometry.x == 0 && geometry.width == 596 && geometry.height == 596);
	geometry = tile_geometry(1, 3, 0, 20, 1000, 600, 2, 60);
	assert(geometry.x == 600 && geometry.y == 20);
	assert(geometry.width == 396 && geometry.height == 296);
	geometry = tile_geometry(2, 3, 0, 20, 1000, 600, 2, 60);
	assert(geometry.x == 600 && geometry.y == 320 && geometry.height == 296);
	geometry = tile_geometry(0, 2, 0, 0, 1000, 600, 2, 70);
	assert(geometry.width == 696);

	one = tree_insert(&root, NULL, &clients[0], 1);
	two = tree_insert(&root, one, &clients[1], 1);
	three = tree_insert(&root, two, &clients[2], 0);
	assert(one && two && three);
	tree_arrange(root, (Geometry){ 0, 0, 800, 600 });
	assert(one->geometry.width == 400 && one->geometry.height == 600);
	assert(two->geometry.x == 400 && two->geometry.height == 300);
	assert(three->geometry.x == 400 && three->geometry.y == 300);
	assert(tree_neighbor(root, one, RIGHT) == two);
	assert(tree_neighbor(root, two, DOWN) == three);
	assert(tree_neighbor(root, one, LEFT) == NULL);
	tree_remove(&root, two);
	tree_arrange(root, (Geometry){ 0, 0, 800, 600 });
	assert(three->geometry.height == 600 && three->geometry.x == 400);
	tree_free(root);

	puts("helper tests passed");
	return 0;
}
