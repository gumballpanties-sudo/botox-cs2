/* visual port 12-07 unit impacts: ADD_VARIABLE lines only, appended inside n_variables::impl_t */
		ADD_VARIABLE( bool, m_vp_impacts_hit_effect, false );
		ADD_VARIABLE( c_color, m_vp_impacts_hit_effect_color, c_color( 173, 192, 255, 255 ) );
		ADD_VARIABLE( float, m_vp_impacts_hit_effect_duration, 0.75f );
		ADD_VARIABLE( float, m_vp_impacts_hit_effect_strength, 60.f );
		ADD_VARIABLE( bool, m_vp_impacts_bullet_impact, false );
		ADD_VARIABLE( int, m_vp_impacts_bullet_impact_type, 0 );
		ADD_VARIABLE( c_color, m_vp_impacts_bullet_impact_fill_color, c_color( 173, 192, 255, 85 ) );
		ADD_VARIABLE( c_color, m_vp_impacts_bullet_impact_edge_color, c_color( 173, 192, 255, 255 ) );
		ADD_VARIABLE( c_color, m_vp_impacts_bullet_impact_spark_color, c_color( 173, 192, 255, 255 ) );
		ADD_VARIABLE( float, m_vp_impacts_bullet_impact_duration, 2.5f );
		ADD_VARIABLE( bool, m_vp_impacts_bullet_impact_glow, true );
		ADD_VARIABLE( float, m_vp_impacts_bullet_impact_glow_strength, 1.f );
		ADD_VARIABLE( bool, m_vp_impacts_hit_marker, false );
		ADD_VARIABLE( int, m_vp_impacts_hit_marker_type, 0 );
		ADD_VARIABLE( float, m_vp_impacts_hit_marker_duration, 2.5f );
		ADD_VARIABLE( c_color, m_vp_impacts_hit_marker_color, c_color( 255, 255, 255, 255 ) );
		ADD_VARIABLE( bool, m_vp_impacts_hit_marker_glow, true );
		ADD_VARIABLE( float, m_vp_impacts_hit_marker_glow_strength, 1.f );
