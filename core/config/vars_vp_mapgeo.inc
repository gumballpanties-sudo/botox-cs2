/* visual port 12-07 unit mapgeo: ADD_VARIABLE lines only, appended inside n_variables::impl_t */
ADD_VARIABLE( bool, m_map_geo_collision, false );
ADD_VARIABLE( c_color, m_map_geo_collision_color, c_color( 89, 191, 255, 166 ) );
ADD_VARIABLE( bool, m_map_geo_clips, false );
ADD_VARIABLE( c_color, m_map_geo_clips_color, c_color( 255, 140, 38, 230 ) );
ADD_VARIABLE( bool, m_map_geo_seams, false );
ADD_VARIABLE( c_color, m_map_geo_seams_color, c_color( 153, 255, 115, 242 ) );
ADD_VARIABLE( bool, m_map_geo_info, false );
ADD_VARIABLE( float, m_map_geo_distance, 1024.f );
ADD_VARIABLE( float, m_map_geo_line_width, 1.f );
