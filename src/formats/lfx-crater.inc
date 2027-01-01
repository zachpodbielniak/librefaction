/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Convex subtraction. Keep the outside fragments of the original faces
 * and the portions of the inward-facing brush skin buried in rock. */
#define CUT_PLANES (14)
#define CUT_EPSILON (0.00001)
#define CUT_CORNERS (48)

typedef struct {
	gdouble p[3], uv[2], light[2];
} LfxCutVertex;

typedef struct {
	guint n;
	LfxCutVertex v[CUT_CORNERS];
} LfxCutPolygon;

typedef struct {
	gdouble normal[3], limit;
} LfxCutPlane;

typedef struct {
	LfxLevel *level;
	LfxCutPlane planes[CUT_PLANES];
	GArray *vertices, *paints, *sections[CUT_PLANES];
	LfxFacePaint lining;
	guint budget;
	gboolean failed;
} LfxCrater;

static gdouble
cut_dot(const gdouble *a, const gdouble *b)
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/* Level winding points from the solid into playable space. */
static LfxCutPlane
cut_plane(const LfxVec3 *v)
{
	gdouble a[] = { v[1].x - v->x, v[1].y - v->y, v[1].z - v->z };
	gdouble b[] = { v[2].x - v->x, v[2].y - v->y, v[2].z - v->z };
	LfxCutPlane plane = { { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
		a[0] * b[1] - a[1] * b[0] }, 0 };
	gdouble length = sqrt(cut_dot(plane.normal, plane.normal));
	guint i;

	if (length > 0) {
		for (i = 0; i < 3; i++) {
			plane.normal[i] /= length;
		}
	}
	plane.limit = plane.normal[0] * v->x + plane.normal[1] * v->y + plane.normal[2] * v->z;
	return plane;
}

/* Split convex polygons without rounding intermediate intersections to
 * float. Both children share exactly the same vertex on a crossing. */
static void
cut_split(LfxCrater *cut, const LfxCutPolygon *src, const LfxCutPlane *plane,
	LfxCutPolygon *inside, LfxCutPolygon *outside)
{
	guint i, j;
	gboolean positive = FALSE, negative = FALSE;

	inside->n = outside->n = 0;
	for (i = 0; i < src->n; i++) {
		const LfxCutVertex *a = src->v + i, *b = src->v + (i + 1) % src->n;
		gdouble da = cut_dot(plane->normal, a->p) - plane->limit;
		gdouble db = cut_dot(plane->normal, b->p) - plane->limit;

		if (MAX(inside->n, outside->n) > CUT_CORNERS - 2) {
			cut->failed = TRUE;
			return;
		}
		positive |= da > CUT_EPSILON;
		negative |= da < -CUT_EPSILON;
		if (da <= CUT_EPSILON) {
			inside->v[inside->n++] = *a;
		}
		if (da >= -CUT_EPSILON) {
			outside->v[outside->n++] = *a;
		}
		if ((da < -CUT_EPSILON && db > CUT_EPSILON) || (da > CUT_EPSILON && db < -CUT_EPSILON)) {
			LfxCutVertex edge;
			gdouble t = da / (da - db);

			for (j = 0; j < 3; j++) {
				edge.p[j] = (1 - t) * a->p[j] + t * b->p[j];
			}
			for (j = 0; j < 2; j++) {
				edge.uv[j] = (1 - t) * a->uv[j] + t * b->uv[j];
				edge.light[j] = (1 - t) * a->light[j] + t * b->light[j];
			}
			inside->v[inside->n++] = edge;
			outside->v[outside->n++] = edge;
		}
	}
	if (!negative) {
		inside->n = 0;
	} else if (!positive) {
		outside->n = 0;
	}
}

static void
cut_emit(LfxCrater *cut, const LfxCutPolygon *poly, LfxFacePaint paint)
{
	guint i, j;

	for (i = 2; i < poly->n; i++) {
		for (j = 0; j < 3; j++) {
			const LfxCutVertex *v = poly->v + (j ? i + j - 2 : 0);
			LfxVec3 p = { v->p[0], v->p[1], v->p[2] };

			paint.uv[2 * j] = v->uv[0];
			paint.uv[2 * j + 1] = v->uv[1];
			paint.lmuv[2 * j] = v->light[0];
			paint.lmuv[2 * j + 1] = v->light[1];
			g_array_append_val(cut->vertices, p);
		}
		g_array_append_val(cut->paints, paint);
	}
}

/* Classify a cell against the unmodified solid. A ray leaving solid
 * meets the back of the boundary. Unmapped space defaults to solid. */
static gboolean
cut_in_rock(LfxCrater *cut, const LfxCutPolygon *poly)
{
	LfxLevel *level = cut->level;
	gfloat centre[3] = { 0 };
	gfloat best = 10000;
	gboolean rock = TRUE;
	guint i, j;

	for (i = 0; i < poly->n; i++) {
		for (j = 0; j < 3; j++) {
			centre[j] += poly->v[i].p[j] / poly->n;
		}
	}
	for (i = 0; i < 6; i++) {
		gfloat dir[3] = { 0 };
		LrgCollisionHit hit;
		guint face;
		LfxCutPlane plane;
		LfxFacePaint paint;

		dir[i / 2] = i % 2 ? 1 : -1;
		if (!lrg_collision_mesh_raycast(level->collision_mesh, centre, dir, best, &hit)) {
			continue;
		}
		face = level->solid_faces ? level->solid_faces[hit.triangle] : hit.triangle;
		paint = paint_at(level, face);
		if (paint.mover || paint.pane) {
			continue;
		}
		plane = cut_plane(&g_array_index(level->collision, LfxVec3, face * 3));
		best = hit.distance;
		rock = plane.normal[i / 2] * dir[i / 2] > 0;
	}
	return rock;
}

/* Partition each cap by the source planes that actually meet it.
 * Only cells in solid need a lining; a room on the other side remains
 * accessible. Abort the entire operation on pathological complexity. */
static void
cut_cells(LfxCrater *cut, LfxCutPolygon *poly, GArray *sections, guint first, guint depth)
{
	guint i;

	if (cut->failed || poly->n < 3) {
		return;
	}
	if (!cut->budget || depth >= 48) {
		cut->failed = TRUE;
		return;
	}
	cut->budget--;
	for (i = first; i < sections->len; i++) {
		LfxCutPolygon a, b;

		cut_split(cut, poly, &g_array_index(sections, LfxCutPlane, i), &a, &b);
		if (a.n >= 3 && b.n >= 3) {
			cut_cells(cut, &a, sections, i + 1, depth + 1);
			cut_cells(cut, &b, sections, i + 1, depth + 1);
			return;
		}
	}
	if (cut_in_rock(cut, poly)) {
		gdouble centre[3] = { 0 };
		guint j;

		/* Cover roundoff when a double-precision rim is stored in
		 * the float mesh. Keep the overlap in the lining plane. */
		for (i = 0; i < poly->n; i++) {
			for (j = 0; j < 3; j++) {
				centre[j] += poly->v[i].p[j] / poly->n;
			}
		}
		for (i = 0; i < poly->n; i++) {
			for (j = 0; j < 3; j++) {
				poly->v[i].p[j] += (poly->v[i].p[j] - centre[j]) * 0.0001;
			}
		}
		cut_emit(cut, poly, cut->lining);
	}
}

/* Start with an oversized inward-facing quad and trim it to the
 * other half spaces. Project the impact material in world metres. */
static void
cut_cap(LfxCrater *cut, guint face, const gdouble *centre, gfloat radius)
{
	const LfxCutPlane *plane = cut->planes + face;
	LfxCutPolygon poly = { .n = 4 };
	guint axis = face < 6 ? face / 2 : 0;
	guint u = (axis + 1) % 3, v = (axis + 2) % 3;
	guint i;

	for (i = 0; i < 4; i++) {
		LfxCutVertex *corner = poly.v + i;

		corner->p[u] = centre[u] + (i == 1 || i == 2 ? 2 : -2) * radius;
		corner->p[v] = centre[v] + (i < 2 ? 2 : -2) * radius * plane->normal[axis];
		corner->p[axis] = (plane->limit - cut_dot(plane->normal, corner->p)) / plane->normal[axis];
		corner->uv[0] = corner->p[u] * 0.5;
		corner->uv[1] = corner->p[v] * 0.5;
	}
	for (i = 0; i < CUT_PLANES && poly.n >= 3; i++) {
		LfxCutPolygon inside, outside;

		if (i != face) {
			cut_split(cut, &poly, cut->planes + i, &inside, &outside);
			poly = inside;
		}
	}
	cut_cells(cut, &poly, cut->sections[face], 0, 0);
}

static gboolean
cut_triangle(LfxCrater *cut, LfxVec3 *tri, LfxFacePaint paint)
{
	LfxCutPolygon poly = { .n = 3 };
	guint i, j;

	for (i = 0; i < 3; i++) {
		poly.v[i].p[0] = tri[i].x;
		poly.v[i].p[1] = tri[i].y;
		poly.v[i].p[2] = tri[i].z;
		for (j = 0; j < 2; j++) {
			poly.v[i].uv[j] = paint.uv[2 * i + j];
			poly.v[i].light[j] = paint.lmuv[2 * i + j];
		}
	}
	for (i = 0; i < CUT_PLANES; i++) {
		LfxCutPolygon inside, outside;

		cut_split(cut, &poly, cut->planes + i, &inside, &outside);
		if (inside.n < 3 || cut->failed) {
			return FALSE;
		}
		cut_emit(cut, &outside, paint);
		poly = inside;
	}
	if (paint.pane) {
		return TRUE;
	}
	for (i = 0; i < CUT_PLANES; i++) {
		const LfxCutPlane *p = cut->planes + i;
		guint contacts = 0;

		for (j = 0; j < poly.n; j++) {
			if (fabs(cut_dot(p->normal, poly.v[j].p) - p->limit) < CUT_EPSILON) {
				contacts++;
			}
		}
		if (contacts >= 2) {
			LfxCutPlane plane = cut_plane(tri);

			g_array_append_val(cut->sections[i], plane);
		}
	}
	return TRUE;
}

guint
lfx_level_subtract_sphere(LfxLevel *self, gfloat x, gfloat y, gfloat z, gfloat radius)
{
	LfxCrater cut = { .level = self, .budget = 8192 };
	gdouble centre[] = { x, y, z };
	guint i, j, changed = 0;
	gdouble nearest = G_MAXDOUBLE;

	g_return_val_if_fail(LFX_IS_LEVEL(self), 0);
	if (!isfinite(radius) || radius <= 0 || self->hardness >= 100 ||
		!isfinite(x) || !isfinite(y) || !isfinite(z) || !lfx_level_collision(self, NULL)) {
		return 0;
	}
	for (i = 0; i < self->geo_boxes->len; i++) {
		LfxGeoBox *box = &g_array_index(self->geo_boxes, LfxGeoBox, i);

		if (point_in_shallow(box, x, y, z)) {
			radius = MIN(radius, box->depth);
		}
	}
	/* Truncated octahedron inscribed in the requested sphere. */
	for (i = 0; i < CUT_PLANES; i++) {
		LfxCutPlane *p = cut.planes + i;

		if (i < 6) {
			p->normal[i / 2] = i % 2 ? 1 : -1;
		} else {
			for (j = 0; j < 3; j++) {
				p->normal[j] = (i - 6) & (1u << j) ? 1 : -1;
			}
		}
		p->limit = cut_dot(p->normal, centre) + radius * (i < 6 ? 0.89 : 1.335);
		cut.sections[i] = g_array_new(FALSE, FALSE, sizeof(LfxCutPlane));
	}
	/* Keep the last supporting floor within one step of the rim.
	 * Probe just off the wall to avoid a grazing ray on its plane. */
	for (i = 0; i < 5; i++) {
		gfloat floor;
		gfloat px = x + (i == 1 ? 0.1f : i == 2 ? -0.1f : 0);
		gfloat pz = z + (i == 3 ? 0.1f : i == 4 ? -0.1f : 0);

		if (lfx_level_raycast(self, px, y + 0.01f, pz, 0, -1, 0, radius + 0.02f, NULL, &floor, NULL, NULL)
			&& !lfx_level_raycast(self, px, y - radius, pz, 0, -1, 0, 10000, NULL, NULL, NULL, NULL)) {
			cut.planes[2].limit = MIN(cut.planes[2].limit, 0.25 - floor);
		}
	}
	cut.vertices = g_array_new(FALSE, FALSE, sizeof(LfxVec3));
	cut.paints = g_array_new(FALSE, FALSE, sizeof(LfxFacePaint));
	for (i = 0; i < self->collision->len && !cut.failed; i += 3) {
		LfxVec3 *tri = &g_array_index(self->collision, LfxVec3, i);
		LfxFacePaint paint = paint_at(self, i / 3);
		guint prior = cut.paints->len;

		for (j = 0; j < 6; j++) {
			const LfxCutPlane *p = cut.planes + j;
			guint k;

			for (k = 0; k < 3; k++) {
				gdouble value = j < 2 ? tri[k].x : j < 4 ? tri[k].y : tri[k].z;

				if (value * p->normal[j / 2] < p->limit) {
					break;
				}
			}
			if (k == 3) {
				break;
			}
		}
		if (j == 6 && !paint.mover && !liquid_face(self, i) && cut_triangle(&cut, tri, paint)) {
			LfxCutPlane plane = cut_plane(tri);
			gdouble distance = fabs(cut_dot(plane.normal, centre) - plane.limit);

			if (!paint.pane && distance < nearest) {
				nearest = distance;
				cut.lining = paint;
				cut.lining.lm = -1;
			}
			changed++;
			continue;
		}
		g_array_set_size(cut.vertices, prior * 3);
		g_array_set_size(cut.paints, prior);
		g_array_append_vals(cut.vertices, tri, 3);
		g_array_append_val(cut.paints, paint);
	}
	for (i = 0; i < CUT_PLANES; i++) {
		if (!cut.failed && nearest < G_MAXDOUBLE) {
			cut_cap(&cut, i, centre, radius);
		}
		g_array_unref(cut.sections[i]);
	}
	if (cut.failed || !changed) {
		g_array_unref(cut.vertices);
		g_array_unref(cut.paints);
		return 0;
	}
	g_array_unref(self->collision);
	g_array_unref(self->paints);
	self->collision = cut.vertices;
	self->paints = cut.paints;
	g_clear_object(&self->nav);
	g_clear_pointer(&self->floor_centres, g_array_unref);
	g_clear_pointer(&self->route_path, g_array_unref);
	self->route_set = self->route_hold = self->route_gain_set = FALSE;
	self->route_still = 0;
	rebuild_mesh_from_collision(self);
	return changed;
}
