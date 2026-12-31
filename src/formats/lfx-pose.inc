/* CPU skinning for installed V3C models and version 7 and 8 RFA clips.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The serialized bind transform maps a model point into joint space.
 * Motion keys are local to the parent, whose index can follow its child.
 */
#define LFX_BONE_LIMIT (128)

typedef struct {
	gfloat m[3][4];
} LfxTransform;

typedef struct {
	guint count;
	guint suppressor;
	guint muzzle;
	gboolean parked;
	gboolean has_palm;
	LfxTransform palm;
	LfxTransform skin[LFX_BONE_LIMIT];
} LfxPose;

typedef struct {
	gint parent;
	guint state;
	LfxTransform local;
	LfxTransform world;
} LfxJoint;

/* Convert the row-vector quaternion convention to our column vectors. */
static gboolean
transform_init(
	LfxTransform *out,
	const gfloat *q,
	const gfloat *t
){
	gfloat x, y, z, w, k;
	guint i;

	x = q[0];
	y = q[1];
	z = q[2];
	w = q[3];
	k = x*x + y*y + z*z + w*w;
	if (!isfinite(k) || k < 0.000001f) {
		return FALSE;
	}
	k = 2.0f / k;
	out->m[0][0] = 1 - k*(y*y + z*z);
	out->m[0][1] = k*(x*y + w*z);
	out->m[0][2] = k*(x*z - w*y);
	out->m[1][0] = k*(x*y - w*z);
	out->m[1][1] = 1 - k*(x*x + z*z);
	out->m[1][2] = k*(y*z + w*x);
	out->m[2][0] = k*(x*z + w*y);
	out->m[2][1] = k*(y*z - w*x);
	out->m[2][2] = 1 - k*(x*x + y*y);
	for (i = 0; i < 3; i++) {
		if (!isfinite(t[i])) {
			return FALSE;
		}
		out->m[i][3] = t[i];
	}
	return TRUE;
}

/* Compose two affine transforms with an implicit final row. */
static void
transform_chain(
	LfxTransform       *out,
	const LfxTransform *a,
	const LfxTransform *b
){
	guint i, j;

	for (i = 0; i < 3; i++) {
		for (j = 0; j < 4; j++) {
			out->m[i][j] = a->m[i][0]*b->m[0][j] + a->m[i][1]*b->m[1][j]
				+ a->m[i][2]*b->m[2][j] + (j == 3 ? a->m[i][3] : 0.0f);
		}
	}
}

/* Visiting a pending parent again means the skeleton contains a cycle. */
static gboolean
joint_resolve(
	LfxJoint *joints,
	guint     index
){
	LfxJoint *joint;

	joint = &joints[index];
	if (joint->state != 0) {
		return joint->state == 2;
	}
	joint->state = 1;
	if (joint->parent < 0) {
		joint->world = joint->local;
	} else {
		if (!joint_resolve(joints, joint->parent)) {
			return FALSE;
		}
		transform_chain(&joint->world, &joints[joint->parent].world, &joint->local);
	}
	joint->state = 2;
	return TRUE;
}

/* Select adjacent timestamped keys and interpolate on the shorter
 * quaternion arc. Translation keys also carry two tangent vectors. */
static void
pose_sample(
	const guint8 *track,
	guint         count,
	gboolean      rotation,
	gfloat        tick,
	gfloat       *value
){
	guint stride, i, n;
	const guint8 *next;
	gfloat span, fraction, dot;
	gfloat other[4];

	stride = rotation ? 16 : 40;
	n = rotation ? 4 : 3;
	while (count > 1 && mesh_u32(track + stride) <= tick) {
		track += stride;
		count--;
	}
	next = count > 1 ? track + stride : track;
	span = (gfloat)mesh_u32(next) - (gfloat)mesh_u32(track);
	fraction = span > 0 ? CLAMP((tick - mesh_u32(track)) / span, 0.0f, 1.0f) : 0.0f;
	dot = 0;
	for (i = 0; i < n; i++) {
		if (rotation) {
			value[i] = (gint16)mesh_u16(track + 4 + 2*i) / 16383.0f;
			other[i] = (gint16)mesh_u16(next + 4 + 2*i) / 16383.0f;
		} else {
			value[i] = mesh_f32(track + 4 + 4*i);
			other[i] = mesh_f32(next + 4 + 4*i);
		}
		dot += value[i] * other[i];
	}
	for (i = 0; i < n; i++) {
		if (rotation && dot < 0) {
			other[i] = -other[i];
		}
		value[i] += fraction * (other[i] - value[i]);
	}
}

/* A model ends with a BONE block and an eight-byte end marker. */
static gboolean
pose_build(
	LfxPose      *pose,
	const guint8 *mesh,
	gsize         size,
	const guint8 *clip,
	gsize         length,
	gfloat        seconds
){
	LfxJoint joints[LFX_BONE_LIMIT];
	guint i, count, start, end;
	gfloat tick;
	const guint8 *bones;

	if (!clip || length < 80 || memcmp(clip, "VMVF", 4)
	    || (mesh_u32(clip + 4) != 7 && mesh_u32(clip + 4) != 8)) {
		return FALSE;
	}
	start = mesh_u32(clip + 16);
	end = mesh_u32(clip + 20);
	count = mesh_u32(clip + 24);
	if (!count || count > LFX_BONE_LIMIT || end <= start || length < 80 + count*4
		|| size < 20 + count*56) {
		return FALSE;
	}
	bones = mesh + size - 20 - count*56;
	if (memcmp(bones, "ENOB", 4) || mesh_u32(bones + 8) != count) {
		return FALSE;
	}
	bones += 12;
	pose->suppressor = G_MAXUINT;
	pose->muzzle = G_MAXUINT;
	pose->parked = FALSE;
	pose->has_palm = FALSE;
	/* Placed bodies request the final key, without wrapping to standing. */
	tick = seconds < 0 ? (gfloat)end : start + fmodf(seconds * 4800.0f, (gfloat)(end - start));
	for (i = 0; i < count; i++) {
		gsize offset;
		const guint8 *track;
		guint nr, nt;
		gfloat q[4], t[3];

		joints[i].state = 0;
		joints[i].parent = (gint32)mesh_u32(bones + 56*i + 52);
		offset = mesh_u32(clip + 80 + i*4);
		if (offset > length - 8 || joints[i].parent >= (gint)count || joints[i].parent < -1) {
			return FALSE;
		}
		track = clip + offset;
		nr = mesh_u16(track + 4);
		nt = mesh_u16(track + 6);
		if (!nr || !nt || nr*16 + nt*40 > length - offset - 8) {
			return FALSE;
		}
		pose_sample(track + 8, nr, TRUE, tick, q);
		pose_sample(track + 8 + nr*16, nt, FALSE, tick, t);
		/* The pistol carries a complete, weighted suppressor. Its hand
		 * track parks it behind the view between the last twist and
		 * the idle pose. Do not interpolate the metre-long jump across
		 * the camera: the barrel owns the part during that handoff. */
		if (joints[i].parent >= 0 && !memcmp(bones + 56*i, "bdbn-silencer01", 16)) {
			const guint8 *key = track + 8 + nr*16;

			pose->suppressor = i;
			pose->muzzle = (guint)joints[i].parent;
			while (nt > 1 && mesh_u32(key + 40) <= tick) {
				key += 40;
				nt--;
			}
			pose->parked = mesh_f32(key + 12) < -0.5f ||
				(nt > 1 && mesh_f32(key + 52) < -0.5f && tick > mesh_u32(key));
		}
		if (!transform_init(&joints[i].local, q, t)) {
			return FALSE;
		}
	}
	for (i = 0; i < count; i++) {
		gfloat q[4], t[3];
		LfxTransform bind;
		guint j;

		for (j = 0; j < 4; j++) {
			q[j] = mesh_f32(bones + i*56 + 24 + j*4);
		}
		for (j = 0; j < 3; j++) {
			t[j] = mesh_f32(bones + i*56 + 40 + j*4);
		}
		if (!joint_resolve(joints, i) || !transform_init(&bind, q, t)) {
			return FALSE;
		}
		transform_chain(&pose->skin[i], &joints[i].world, &bind);
		/* The separate explosive is positioned in palm space, before
		 * the inverse bind transform used for weighted vertices. */
		if (!memcmp(bones + i*56, "hand-bdbn-palm-r", sizeof("hand-bdbn-palm-r"))) {
			pose->palm = joints[i].world;
			pose->has_palm = TRUE;
		}
	}
	pose->count = count;
	return TRUE;
}

/* Quantized weights sometimes sum to 254. Normalize by the actual sum. */
static void
pose_vertex(
	const LfxPose *pose,
	const guint8  *weights,
	gfloat        *v
){
	gfloat result[3] = { 0 };
	guint total, i, j;

	total = 0;
	for (i = 0; i < 4; i++) {
		guint bone;

		bone = weights[4+i];
		if (weights[i] == 0 || bone >= pose->count) {
			continue;
		}
		for (j = 0; j < 3; j++) {
			const gfloat *row;

			row = pose->skin[bone].m[j];
			result[j] += weights[i] * (row[0]*v[0] + row[1]*v[1] + row[2]*v[2] + row[3]);
		}
		total += weights[i];
	}
	if (total) {
		for (i = 0; i < 3; i++) {
			v[i] = result[i] / total;
		}
	}
}
