#include "render/view_transform.h"

#include <cassert>

int main()
{
    vcs::ViewTransform transform;
    transform.scale = 4.0;
    transform.panX = 0.9;
    transform.panY = -0.9;
    transform.normalize();

    assert(transform.scale == 4.0);
    assert(transform.panX <= 0.375 + 1e-9);
    assert(transform.panY >= -0.375 - 1e-9);

    transform.scale = 0.2;
    transform.panX = 0.3;
    transform.panY = 0.2;
    transform.normalize();
    assert(transform.scale == 1.0);
    assert(transform.panX == 0.0);
    assert(transform.panY == 0.0);
    return 0;
}
