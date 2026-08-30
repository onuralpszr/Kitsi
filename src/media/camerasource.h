// SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <gst/gst.h>

/**
 * Getting usable pictures out of a camera.
 *
 * Left to negotiate freely, a camera and a pipeline settle on the first format they
 * can both manage, which on a typical webcam is the largest uncompressed one it
 * offers: 1920x1080 at five frames a second. Nothing about that is an error, and it
 * looks like a slideshow. Choosing the format deliberately is what makes the picture
 * move, so it is done here rather than left to chance.
 */
namespace CameraSource {

/** No picture wider than this is worth sending to a conference. */
constexpr int MaxWidth = 1280;

/** Below this a picture reads as a slideshow rather than as a moving image. */
constexpr int SmoothFramerate = 24;

/**
 * Picks the format to ask for out of everything @p offered lists.
 *
 * Prefers a smooth picture over a large one, and among equals prefers the taller
 * picture and then the compressed one, since JPEG fits down a USB cable at sizes raw
 * video does not. @p maxHeight caps how tall a picture is worth asking for. Returns
 * null when nothing is suitable, which leaves the camera to decide for itself.
 */
GstCaps *bestFormat(GstCaps *offered, int maxHeight = 720);

/**
 * Wraps @p source into a bin that emits raw video.
 *
 * Takes ownership of @p source and of @p wanted, which may be null when the format
 * cannot be chosen ahead of time.
 */
GstElement *wrap(GstElement *source, GstCaps *wanted);

/**
 * The kind of picture @p offered contains, with no size or rate attached.
 *
 * A camera another application is already using cannot be asked to change format:
 * the request comes back as "device or resource busy". Asking for nothing at all
 * does not work either, because pipewiresrc will not choose a format for itself and
 * fails with "target not found" when downstream would accept anything. Naming the
 * kind and leaving the rest open is what threads that needle.
 */
GstCaps *anyFormatLike(GstCaps *offered);

}
