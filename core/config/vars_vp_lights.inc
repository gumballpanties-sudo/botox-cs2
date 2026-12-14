/* visual port 12-14 unit lights (amphs): ADD_VARIABLE lines only, appended inside n_variables::impl_t */
		/* dynamic light: master m_dlight, local m_dlight_local / _local_color / _radius, exponent m_dlight_brightness ( variables.h ) */
		ADD_VARIABLE( float, m_vp_lights_dlight_local_z, 2.f );
		ADD_VARIABLE( bool, m_vp_lights_dlight_enemies, false );
		ADD_VARIABLE( c_color, m_vp_lights_dlight_enemies_color, c_color( 255, 60, 60, 255 ) );
		ADD_VARIABLE( float, m_vp_lights_dlight_enemies_radius, 300.f );
		ADD_VARIABLE( float, m_vp_lights_dlight_enemies_z, 2.f );
		ADD_VARIABLE( bool, m_vp_lights_dlight_teammates, false );
		ADD_VARIABLE( c_color, m_vp_lights_dlight_teammates_color, c_color( 60, 180, 255, 255 ) );
		ADD_VARIABLE( float, m_vp_lights_dlight_teammates_radius, 300.f );
		ADD_VARIABLE( float, m_vp_lights_dlight_teammates_z, 2.f );
