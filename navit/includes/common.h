#pragma once

/**
 * @brief The steps of Graphics::draw_mode()
 *
 * Drawing has to begin before anything is drawn and to end afterwards. BeginClear also removes what was drawn before.
 */
enum class DrawMode { Begin, End, BeginClear };
