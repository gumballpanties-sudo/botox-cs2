/* visual port 12-07 unit hud: ADD_VARIABLE lines only, appended inside n_variables::impl_t */
		ADD_VARIABLE( bool, m_hat, false );
		ADD_VARIABLE( int, m_hat_type, 0 );
		ADD_VARIABLE( c_color, m_hat_color, c_color( 255, 171, 234, 160 ) );
		ADD_VARIABLE( c_color, m_hat_secondary_color, c_color( 173, 192, 255, 160 ) );
		ADD_VARIABLE( bool, m_hat_glow, true );
		ADD_VARIABLE( float, m_hat_glow_strength, 1.f );

		ADD_VARIABLE( bool, m_scope_overlay, false );
		ADD_VARIABLE( float, m_scope_overlay_line_length, 125.f );
		ADD_VARIABLE( float, m_scope_overlay_gap, 8.f );
		ADD_VARIABLE( float, m_scope_overlay_thickness, 0.5f );
		ADD_VARIABLE( float, m_scope_overlay_anim_speed, 10.f );
		ADD_VARIABLE( c_color, m_scope_overlay_color, c_color( 173, 192, 255, 255 ) );
		ADD_VARIABLE( bool, m_scope_overlay_fade_in, true );
		ADD_VARIABLE( bool, m_scope_overlay_glow, true );
		ADD_VARIABLE( float, m_scope_overlay_glow_strength, 1.f );

		ADD_VARIABLE( bool, m_scoreboard_weapons, false );
		ADD_VARIABLE( c_color, m_scoreboard_weapons_color, c_color( 255, 255, 0, 255 ) );

		ADD_VARIABLE( bool, m_reveal_radar, false );
