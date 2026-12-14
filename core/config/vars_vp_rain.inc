/* visual port 12-14 unit rain (amphs): ADD_VARIABLE lines only, appended inside n_variables::impl_t */
		ADD_VARIABLE( bool, m_vp_rain_lightning, false );
		ADD_VARIABLE( int, m_vp_rain_lightning_style, 0 );
		ADD_VARIABLE( float, m_vp_rain_lightning_interval, 3.f );
		ADD_VARIABLE( float, m_vp_rain_lightning_intensity, 1.f );
		ADD_VARIABLE( bool, m_vp_rain_thunder_sound, false );
		ADD_VARIABLE( float, m_vp_rain_thunder_volume, 80.f );

		ADD_VARIABLE( bool, m_vp_rain_droplets, false );
		ADD_VARIABLE( float, m_vp_rain_droplets_intensity, 1.f );
		ADD_VARIABLE( float, m_vp_rain_droplets_density, 1.f );
		ADD_VARIABLE( float, m_vp_rain_droplets_speed, 0.35f );
		ADD_VARIABLE( float, m_vp_rain_droplets_size, 1.f );
		ADD_VARIABLE( float, m_vp_rain_droplets_fog, 0.35f );
		ADD_VARIABLE( float, m_vp_rain_droplets_react, 1.f );

		ADD_VARIABLE( bool, m_vp_rain_frost_indoors, true );
